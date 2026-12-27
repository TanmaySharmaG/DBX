#include "structures.hpp"
#include <chrono>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <unordered_set>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#else
#include <unistd.h>
#endif
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
static std::string upper(std::string s) {for (char& c:s)c=static_cast<char>(std::toupper(static_cast<unsigned char>(c)));return s;}
static std::string lower(std::string s) {for (char& c:s)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));return s;}
static double elapsed(Clock::time_point t) {return std::chrono::duration<double,std::milli>(Clock::now()-t).count();}
static std::string display(const json& v) {return v.is_string()?v.get<std::string>():v.dump();}
static std::string keyOf(const json& v) {return v.is_number()?json(v.get<double>()).dump():v.dump();}
static int compare(const json& a,const json& b) {
  if (a.is_null()) return b.is_null()?0:-1;
  if (b.is_null()) return 1;
  if(a.is_number()&&b.is_number()){double x=a.get<double>(),y=b.get<double>();return x<y?-1:x>y?1:0;}
  auto x=display(a),y=display(b);return x<y?-1:x>y?1:0;
}
struct Token {std::string text; bool quoted=false; size_t position=0;};
static std::vector<Token> tokenize(const std::string& sql) {
  if(sql.size()>65536)throw std::runtime_error("Query exceeds 64 KiB.");
  std::vector<Token> out;
  for(size_t i=0;i<sql.size();){
    if(std::isspace(static_cast<unsigned char>(sql[i]))){++i;continue;}
    if(sql[i]=='-'&&i+1<sql.size()&&sql[i+1]=='-'){while(i<sql.size()&&sql[i]!='\n')++i;continue;}
    size_t start=i;
    if(sql[i]=='\''){
      ++i;std::string value;bool closed=false;
      while(i<sql.size()){if(sql[i]=='\''){if(i+1<sql.size()&&sql[i+1]=='\''){value+='\'';i+=2;}else{++i;closed=true;break;}}else value+=sql[i++];}
      if(!closed)throw std::runtime_error("Unterminated string at position "+std::to_string(start+1)+".");
      out.push_back({value,true,start});continue;
    }
    if(std::isalpha(static_cast<unsigned char>(sql[i]))||sql[i]=='_') {++i;while(i<sql.size()&&(std::isalnum(static_cast<unsigned char>(sql[i]))||sql[i]=='_'))++i;}
    else if(std::isdigit(static_cast<unsigned char>(sql[i]))||((sql[i]=='-'||sql[i]=='+')&&i+1<sql.size()&&std::isdigit(static_cast<unsigned char>(sql[i+1])))){
      ++i;while(i<sql.size()&&(std::isdigit(static_cast<unsigned char>(sql[i]))||sql[i]=='.'))++i;
      if(i<sql.size()&&(sql[i]=='e'||sql[i]=='E')){++i;if(i<sql.size()&&(sql[i]=='+'||sql[i]=='-'))++i;while(i<sql.size()&&std::isdigit(static_cast<unsigned char>(sql[i])))++i;}
    }else{++i;if(i<sql.size()&&((sql[start]=='<'&&(sql[i]=='='||sql[i]=='>'))||(sql[start]=='>'&&sql[i]=='=')||(sql[start]=='!'&&sql[i]=='=')))++i;}
    out.push_back({sql.substr(start,i-start),false,start});
  }
  return out;
}
class Parser {
  std::vector<Token> tokens;size_t pos=0;
public:
  explicit Parser(const std::string& sql):tokens(tokenize(sql)){}
  std::string peek()const{return pos<tokens.size()&&!tokens[pos].quoted?upper(tokens[pos].text):"";}
  bool eat(const std::string& s){if(peek()==s){++pos;return true;}return false;}
  void expect(const std::string& s){if(!eat(s))throw std::runtime_error("Expected "+s+" near "+(pos<tokens.size()?"'"+tokens[pos].text+"'":"end of query")+".");}
  std::string identifier(){if(pos>=tokens.size()||tokens[pos].quoted||tokens[pos].text.empty()||(!std::isalpha(static_cast<unsigned char>(tokens[pos].text[0]))&&tokens[pos].text[0]!='_'))throw std::runtime_error("Expected a table or column name.");return tokens[pos++].text;}
  json literal(){if(pos>=tokens.size())throw std::runtime_error("Expected a value.");auto t=tokens[pos++];if(t.quoted){if(t.text.size()>4096)throw std::runtime_error("TEXT values are limited to 4096 bytes.");return t.text;}if(upper(t.text)=="NULL")return nullptr;try{size_t used=0;double d=std::stod(t.text,&used);if(used!=t.text.size()||!std::isfinite(d))throw std::runtime_error("number");if(t.text.find_first_of(".eE")==std::string::npos){auto v=std::stoll(t.text);if(v>9007199254740991LL||v< -9007199254740991LL)throw std::runtime_error("range");return v;}return d;}catch(...){throw std::runtime_error("Expected a finite number, NULL, or a single-quoted string (integers must be JavaScript-safe).");}}
  void end(){eat(";");if(pos!=tokens.size())throw std::runtime_error("Only one statement is allowed per execution; unsupported syntax near '"+tokens[pos].text+"'.");}
};
struct Column {std::string name,type;bool primary=false,notNull=false;};
struct Index {
  BPlusTree tree;Trie trie;SkipList skip;
};
struct Table {
  std::string name;std::vector<Column> columns;std::vector<std::vector<json>> rows;
  std::vector<std::unique_ptr<Index>> indexes;
  std::unordered_map<std::string,size_t> hash;
  BloomFilter bloom;
  size_t pk=0;
  int column(const std::string& name)const{for(size_t i=0;i<columns.size();++i)if(lower(columns[i].name)==lower(name))return static_cast<int>(i);throw std::runtime_error("Unknown column '"+name+"'.");}
  json schema()const{json s=json::array();for(auto& c:columns)s.push_back({{"name",c.name},{"type",c.type},{"primary",c.primary},{"notNull",c.notNull}});return s;}
  void validate(std::vector<json>& row)const{
    if(row.size()!=columns.size())throw std::runtime_error("Column count does not match value count.");
    for(size_t i=0;i<row.size();++i){auto& v=row[i];auto& c=columns[i];
      if(v.is_null()){if(c.primary||c.notNull)throw std::runtime_error(c.name+" cannot be NULL.");continue;}
      if(c.type=="INT"&&!v.is_number_integer())throw std::runtime_error(c.name+" requires an INT value.");
      if(c.type=="INT"&&std::abs(v.get<double>())>9007199254740991.0)throw std::runtime_error(c.name+" is outside the safe integer range.");
      if(c.type=="REAL"&&!v.is_number())throw std::runtime_error(c.name+" requires a REAL value.");
      if(c.type=="TEXT"&&!v.is_string())throw std::runtime_error(c.name+" requires a TEXT value.");
      if(c.type=="TEXT"&&v.get_ref<const std::string&>().size()>4096)throw std::runtime_error(c.name+" exceeds the 4096-byte TEXT limit.");
    }
  }
  void rebuild(){
    indexes.clear();hash.clear();bloom=BloomFilter(rows.size());
    for(size_t c=0;c<columns.size();++c){indexes.push_back(std::make_unique<Index>());if(columns[c].primary)pk=c;}
    for(size_t r=0;r<rows.size();++r){auto key=keyOf(rows[r][pk]);hash[key]=r;bloom.add(key);
      for(size_t c=0;c<columns.size();++c){auto& v=rows[r][c];if(v.is_number()){indexes[c]->tree.add(v.get<double>(),r);indexes[c]->skip.add(v.get<double>(),r);}else if(v.is_string())indexes[c]->trie.add(v.get<std::string>(),r);}
    }
  }
};
struct Condition {int col;std::string op;json first,second;};
struct Match {std::vector<size_t> rows;std::string path="Linear scan";size_t examined=0;};

class Engine {
  fs::path directory,file;
  std::map<std::string,Table> tables;
  LRUCache cache;
  uint64_t queries=0,failed=0,rowsExamined=0,snapshotReads=0,snapshotWrites=0,revision=0;
  double totalTime=0;
  std::string lastError;
  Table& table(const std::string& name){auto it=tables.find(lower(name));if(it==tables.end())throw std::runtime_error("Table '"+name+"' does not exist.");return it->second;}
  void save(){
    json data={{"format",1},{"revision",revision+1},{"tables",json::array()}};
    for(auto& [key,t]:tables)data["tables"].push_back({{"name",t.name},{"columns",t.schema()},{"rows",t.rows}});
    const fs::path temp=directory/"dbx.json.tmp";
    {std::ofstream stream(temp,std::ios::binary|std::ios::trunc);if(!stream)throw std::runtime_error("Cannot open storage snapshot for writing.");stream<<data.dump(2);stream.flush();if(!stream)throw std::runtime_error("Could not persist snapshot (check disk space).");}
#ifdef _WIN32
    if(!MoveFileExW(temp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))throw std::runtime_error("Could not atomically replace storage snapshot.");
#else
    fs::rename(temp,file);
#endif
    ++snapshotWrites;++revision;
  }
  std::vector<Condition> where(Parser& p,const Table& t){
    std::vector<Condition> out;if(!p.eat("WHERE"))return out;
    do{
      Condition c;c.col=t.column(p.identifier());
      if(p.eat("BETWEEN")){c.op="BETWEEN";c.first=p.literal();p.expect("AND");c.second=p.literal();}
      else if(p.eat("STARTS")){p.expect("WITH");c.op="PREFIX";c.first=p.literal();if(!c.first.is_string())throw std::runtime_error("STARTS WITH requires a TEXT prefix.");}
      else if(p.eat("IS")){c.op=p.eat("NOT")?"NOT NULL":"NULL";p.expect("NULL");}
      else{for(auto op:{"=","!=","<>","<=",">=","<",">"})if(p.eat(op)){c.op=op;break;}if(c.op.empty())throw std::runtime_error("Expected a comparison operator.");c.first=p.literal();}
      auto& col=t.columns[c.col];
      if(c.op=="PREFIX"&&col.type!="TEXT")throw std::runtime_error("STARTS WITH requires a TEXT column.");
      for(auto& value:{c.first,c.second})if(!value.is_null()&&((col.type=="TEXT"&&!value.is_string())||(col.type!="TEXT"&&!value.is_number())))throw std::runtime_error("WHERE value type does not match "+col.name+".");
      out.push_back(c);
    }while(p.eat("AND"));return out;
  }
  bool matches(const std::vector<json>& row,const std::vector<Condition>& conds)const{
    for(auto& c:conds){const json& v=row[c.col];
      if(c.op=="NULL"){if(!v.is_null())return false;continue;}
      if(c.op=="NOT NULL"){if(v.is_null())return false;continue;}
      if(v.is_null()||c.first.is_null())return false;
      int cmp=compare(v,c.first);
      if(c.op=="="&&cmp!=0)return false;
      if((c.op=="!="||c.op=="<>")&&cmp==0)return false;
      if(c.op=="<"&&cmp>=0)return false;
      if(c.op==">"&&cmp<=0)return false;
      if(c.op=="<="&&cmp>0)return false;
      if(c.op==">="&&cmp<0)return false;
      if(c.op=="BETWEEN"&&(cmp<0||c.second.is_null()||compare(v,c.second)>0))return false;
      if(c.op=="PREFIX"&&v.get_ref<const std::string&>().rfind(c.first.get_ref<const std::string&>(),0)!=0)return false;
    }return true;
  }
  Match find(Table& t,const std::vector<Condition>& conds,const std::string& strategy="auto"){
    Match m;bool indexed=false;
    if(strategy!="linear")for(auto& c:conds){
      if(c.col==static_cast<int>(t.pk)&&c.op=="="&&!c.first.is_null()){
        auto key=keyOf(c.first);m.path="Bloom Filter → Hash Table";
        if(t.bloom.maybe(key)){auto it=t.hash.find(key);if(it!=t.hash.end())m.rows.push_back(it->second);}else m.path="Bloom Filter → definitely absent";
        indexed=true;break;
      }
      if(c.op=="PREFIX") {m.rows=t.indexes[c.col]->trie.prefix(c.first.get<std::string>());m.path="Trie prefix index";indexed=true;break;}
      if(t.columns[c.col].type!="TEXT"&&!c.first.is_null()&&(c.op=="BETWEEN"||c.op=="="||c.op=="<"||c.op==">"||c.op=="<="||c.op==">=")){
        double lo=-INFINITY,hi=INFINITY,x=c.first.get<double>();
        if(c.op=="BETWEEN"){if(c.second.is_null()){indexed=true;break;}lo=x;hi=c.second.get<double>();}else if(c.op=="="){lo=hi=x;}else if(c.op==">"||c.op==">=")lo=x;else hi=x;
        if(strategy=="skip"){m.rows=t.indexes[c.col]->skip.range(lo,hi);m.path="Skip List range index";}else{m.rows=t.indexes[c.col]->tree.range(lo,hi);m.path="B+ Tree range index";}indexed=true;break;
      }
    }
    if(!indexed){m.rows.resize(t.rows.size());std::iota(m.rows.begin(),m.rows.end(),0);}
    m.examined=m.rows.size();
    m.rows.erase(std::remove_if(m.rows.begin(),m.rows.end(),[&](size_t r){return !matches(t.rows[r],conds);}),m.rows.end());
    std::sort(m.rows.begin(),m.rows.end());return m;
  }
  json select(Parser& p,const std::string& strategy){
    bool all=p.eat("*"),count=false;std::vector<std::string> projection;
    if(!all){if(p.eat("COUNT")){p.expect("(");p.expect("*");p.expect(")");count=true;}else{do{projection.push_back(p.identifier());}while(p.eat(","));}}
    p.expect("FROM");auto& t=table(p.identifier());auto conds=where(p,t);
    int order=-1;bool desc=false;
    if(p.eat("ORDER")){p.expect("BY");order=t.column(p.identifier());desc=p.eat("DESC");if(!desc)p.eat("ASC");}
    size_t limit=1000,offset=0;
    if(p.eat("LIMIT")){auto value=p.literal();if(!value.is_number_integer()||value.get<int64_t>()<0||value.get<int64_t>()>5000)throw std::runtime_error("LIMIT must be an integer from 0 to 5000.");limit=value.get<size_t>();}
    if(p.eat("OFFSET")){auto value=p.literal();if(!value.is_number_integer()||value.get<int64_t>()<0)throw std::runtime_error("OFFSET must be a nonnegative integer.");offset=value.get<size_t>();}
    p.end();auto m=find(t,conds,strategy);rowsExamined+=m.examined;
    std::vector<int> cols;if(all)for(size_t i=0;i<t.columns.size();++i)cols.push_back(static_cast<int>(i));else for(auto& name:projection)cols.push_back(t.column(name));
    if(order>=0)std::stable_sort(m.rows.begin(),m.rows.end(),[&](size_t a,size_t b){int cmp=compare(t.rows[a][order],t.rows[b][order]);return desc?cmp>0:cmp<0;});
    json columns=json::array(),rows=json::array();
    if(count){columns.push_back({{"name","COUNT(*)"},{"type","INT"}});if(offset==0&&limit>0)rows.push_back(json::array({m.rows.size()}));}
    else{for(auto c:cols)columns.push_back({{"name",t.columns[c].name},{"type",t.columns[c].type}});
      for(size_t i=offset;i<m.rows.size()&&i-offset<limit;++i){json row=json::array();for(auto c:cols)row.push_back(t.rows[m.rows[i]][c]);rows.push_back(row);}}
    return {{"columns",columns},{"rows",rows},{"rowCount",rows.size()},{"totalMatching",count?1:m.rows.size()},{"truncated",!count&&m.rows.size()>offset+rows.size()},{"affectedRows",0},{"accessPath",m.path},{"rowsExamined",m.examined},{"table",t.name}};
  }
  json create(Parser& p){
    p.expect("TABLE");auto name=p.identifier();if(name.size()>64)throw std::runtime_error("Table names are limited to 64 characters.");if(tables.count(lower(name)))throw std::runtime_error("Table already exists.");
    if(tables.size()>=32)throw std::runtime_error("This mini engine supports up to 32 tables.");
    Table t;t.name=name;p.expect("(");bool hasPK=false;
    do{Column c;c.name=p.identifier();c.type=p.identifier();c.type=upper(c.type);if(c.name.size()>64)throw std::runtime_error("Column names are limited to 64 characters.");if(c.type!="INT"&&c.type!="REAL"&&c.type!="TEXT")throw std::runtime_error("Supported types: INT, REAL, TEXT.");
      if(p.eat("PRIMARY")){p.expect("KEY");if(hasPK)throw std::runtime_error("Only one primary key is supported.");c.primary=c.notNull=true;hasPK=true;}
      if(p.eat("NOT")){p.expect("NULL");c.notNull=true;}
      for(auto& existing:t.columns)if(lower(existing.name)==lower(c.name))throw std::runtime_error("Duplicate column name.");
      t.columns.push_back(c);if(t.columns.size()>24)throw std::runtime_error("Maximum 24 columns per table.");
    }while(p.eat(","));p.expect(")");p.end();
    if(!hasPK)throw std::runtime_error("Declare one column PRIMARY KEY (INT or TEXT).");
    for(auto& c:t.columns)if(c.primary&&c.type=="REAL")throw std::runtime_error("Primary key must be INT or TEXT.");
    t.rebuild();tables.emplace(lower(name),std::move(t));try{save();}catch(...){tables.erase(lower(name));throw;}
    cache.clear();return {{"message","Table "+name+" created."},{"affectedRows",0},{"accessPath","Schema catalog"}};
  }
  json insert(Parser& p){
    p.expect("INTO");auto& t=table(p.identifier());std::vector<int> cols;
    if(p.eat("(")){do{int col=t.column(p.identifier());if(std::find(cols.begin(),cols.end(),col)!=cols.end())throw std::runtime_error("Duplicate insert column.");cols.push_back(col);}while(p.eat(","));p.expect(")");}
    else for(size_t i=0;i<t.columns.size();++i)cols.push_back(static_cast<int>(i));
    p.expect("VALUES");std::vector<std::vector<json>> pending;std::unordered_set<std::string> keys;
    do{p.expect("(");std::vector<json> values;do{values.push_back(p.literal());}while(p.eat(","));p.expect(")");if(values.size()!=cols.size())throw std::runtime_error("Column count does not match value count.");std::vector<json> row(t.columns.size(),nullptr);for(size_t i=0;i<cols.size();++i)row[cols[i]]=values[i];t.validate(row);auto key=keyOf(row[t.pk]);if(t.hash.count(key)||!keys.insert(key).second)throw std::runtime_error("Duplicate primary key: "+display(row[t.pk])+".");pending.push_back(std::move(row));if(pending.size()>1000)throw std::runtime_error("Insert at most 1000 rows per statement.");}while(p.eat(","));p.end();
    if(t.rows.size()+pending.size()>500000)throw std::runtime_error("Table limit is 500,000 rows.");
    size_t old=t.rows.size();for(auto& row:pending)t.rows.push_back(std::move(row));
    try{t.rebuild();save();}catch(...){t.rows.resize(old);t.rebuild();throw;}
    cache.clear();return {{"message",std::to_string(pending.size())+" record(s) inserted."},{"affectedRows",pending.size()},{"accessPath","Heap storage → index rebuild"}};
  }
  json update(Parser& p){
    auto& t=table(p.identifier());p.expect("SET");std::map<int,json> changes;
    do{int col=t.column(p.identifier());p.expect("=");if(changes.count(col))throw std::runtime_error("Duplicate assignment.");changes[col]=p.literal();}while(p.eat(","));auto conds=where(p,t);p.end();auto m=find(t,conds);rowsExamined+=m.examined;
    auto next=t.rows;for(auto r:m.rows){for(auto& [c,v]:changes)next[r][c]=v;t.validate(next[r]);}
    std::unordered_set<std::string> keys;for(auto& row:next)if(!keys.insert(keyOf(row[t.pk])).second)throw std::runtime_error("UPDATE would create duplicate primary keys.");
    auto old=std::move(t.rows);t.rows=std::move(next);try{t.rebuild();save();}catch(...){t.rows=std::move(old);t.rebuild();throw;}
    cache.clear();return {{"message",std::to_string(m.rows.size())+" record(s) updated."},{"affectedRows",m.rows.size()},{"accessPath",m.path+" → index rebuild"},{"rowsExamined",m.examined}};
  }
  json remove(Parser& p){
    p.expect("FROM");auto& t=table(p.identifier());auto conds=where(p,t);p.end();auto m=find(t,conds);rowsExamined+=m.examined;
    std::unordered_set<size_t> deleted(m.rows.begin(),m.rows.end());std::vector<std::vector<json>> next;for(size_t i=0;i<t.rows.size();++i)if(!deleted.count(i))next.push_back(t.rows[i]);
    auto old=std::move(t.rows);t.rows=std::move(next);try{t.rebuild();save();}catch(...){t.rows=std::move(old);t.rebuild();throw;}
    cache.clear();return {{"message",std::to_string(m.rows.size())+" record(s) deleted."},{"affectedRows",m.rows.size()},{"accessPath",m.path+" → index rebuild"},{"rowsExamined",m.examined}};
  }
  json heap(Table& t,int col,size_t k)const{
    using Item=std::pair<double,size_t>;std::priority_queue<Item,std::vector<Item>,std::greater<Item>> h;
    for(size_t i=0;i<t.rows.size();++i)if(t.rows[i][col].is_number()){h.emplace(t.rows[i][col].get<double>(),i);if(h.size()>k)h.pop();}
    json heapOrder=json::array(),best=json::array();auto copy=h;while(!copy.empty()){auto [value,row]=copy.top();copy.pop();heapOrder.push_back({{"key",value},{"row",row},{"record",t.rows[row]}});}while(!h.empty()){auto [value,row]=h.top();h.pop();best.push_back({{"key",value},{"row",row},{"record",t.rows[row]}});}std::reverse(best.begin(),best.end());
    // Recreate the retained top-k heap's actual array representation for rendering.
    std::vector<Item> array;for(auto& item:heapOrder)array.emplace_back(item["key"].get<double>(),item["row"].get<size_t>());std::make_heap(array.begin(),array.end(),std::greater<Item>());
    json nodes=json::array();for(auto& [value,row]:array)nodes.push_back({{"key",value},{"row",row}});
    return {{"nodes",nodes},{"top",best},{"k",k},{"column",t.columns[col].name},{"recordsScanned",t.rows.size()}};
  }
public:
  explicit Engine(fs::path dir):directory(std::move(dir)),file(directory/"dbx.json"){
    fs::create_directories(directory);
    if(fs::exists(file)){
      std::ifstream stream(file);json data;stream>>data;if(data.value("format",0)!=1)throw std::runtime_error("Unsupported DBX snapshot format.");revision=data.value("revision",0ULL);++snapshotReads;
      if(!data.at("tables").is_array()||data.at("tables").size()>32)throw std::runtime_error("Invalid table catalog in snapshot.");
      for(auto& item:data.at("tables")){
        Table t;t.name=item.at("name");if(t.name.empty()||t.name.size()>64||tables.count(lower(t.name)))throw std::runtime_error("Invalid or duplicate table name in snapshot.");
        if(!item.at("columns").is_array()||item.at("columns").empty()||item.at("columns").size()>24)throw std::runtime_error("Invalid column catalog in snapshot.");
        std::unordered_set<std::string> names;size_t primaryCount=0;
        for(auto& c:item.at("columns")){
          Column col{c.at("name"),c.at("type"),c.value("primary",false),c.value("notNull",false)};
          if(col.name.empty()||col.name.size()>64||!names.insert(lower(col.name)).second||(col.type!="INT"&&col.type!="REAL"&&col.type!="TEXT"))throw std::runtime_error("Invalid column schema in snapshot.");
          if(col.primary){++primaryCount;if(col.type=="REAL")throw std::runtime_error("Invalid REAL primary key in snapshot.");}
          t.columns.push_back(col);
        }
        if(primaryCount!=1)throw std::runtime_error("Snapshot table requires exactly one primary key.");
        t.rows=item.at("rows").get<std::vector<std::vector<json>>>();if(t.rows.size()>500000)throw std::runtime_error("Too many rows in snapshot.");
        for(auto& row:t.rows)t.validate(row);
        t.rebuild();
        if(t.hash.size()!=t.rows.size())throw std::runtime_error("Duplicate primary keys in snapshot.");
        tables.emplace(lower(t.name),std::move(t));
      }
    }
  }
  json query(const std::string& sql,const std::string& strategy="auto"){
    auto start=Clock::now();++queries;json out;std::string command="UNKNOWN";
    try{
      Parser p(sql);command=p.peek();bool cached=false;
      if(command=="SELECT"&&strategy=="auto")cached=cache.get(sql,out);
      if(!cached){if(p.eat("SELECT"))out=select(p,strategy);else if(p.eat("CREATE"))out=create(p);else if(p.eat("INSERT"))out=insert(p);else if(p.eat("UPDATE"))out=update(p);else if(p.eat("DELETE"))out=remove(p);else throw std::runtime_error("Supported statements: CREATE TABLE, INSERT, SELECT, UPDATE, DELETE.");if(command=="SELECT"&&strategy=="auto")cache.put(sql,out);}
      auto originalPath=out.value("accessPath",std::string(""));out["indexPath"]=originalPath;
      out["cacheStatus"]=command=="SELECT"?(strategy=="auto"?(cached?"HIT":"MISS"):"BYPASS"):"INVALIDATED";
      if(cached){out["accessPath"]="LRU result cache";out["rowsExamined"]=0;}
      out["ok"]=true;out["type"]=command;
    }catch(const std::exception& e){++failed;out={{"ok",false},{"error",e.what()},{"type",command},{"cacheStatus","N/A"},{"accessPath","—"}};}
    out["executionMs"]=elapsed(start);totalTime+=out["executionMs"].get<double>();out["revision"]=revision;return out;
  }
  json catalog()const{
    json out=json::array();for(auto& [name,t]:tables){size_t indexes=2;for(auto& c:t.columns)indexes+=c.type=="TEXT"?1:2;out.push_back({{"name",t.name},{"columns",t.schema()},{"recordCount",t.rows.size()},{"primaryKey",t.columns[t.pk].name},{"indexCount",indexes}});}return out;
  }
  json stats()const{
    size_t records=0;for(auto& [name,t]:tables)records+=t.rows.size();json files=json::array();size_t bytes=0;
    if(fs::exists(file)){bytes=fs::file_size(file);files.push_back({{"name","dbx.json"},{"bytes",bytes},{"kind","Atomic JSON snapshot"}});}
    json memory=nullptr;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};if(GetProcessMemoryInfo(GetCurrentProcess(),&counters,sizeof(counters)))memory=counters.WorkingSetSize;
#elif defined(__linux__)
    std::ifstream statm("/proc/self/statm");uint64_t total=0,resident=0;if(statm>>total>>resident)memory=resident*sysconf(_SC_PAGESIZE);
#endif
    return {{"records",records},{"tableCount",tables.size()},{"queries",queries},{"failed",failed},{"averageMs",queries?totalTime/queries:0},{"cache",cache.snapshot()},{"storageBytes",bytes},{"files",files},{"rowsExamined",rowsExamined},{"snapshotReads",snapshotReads},{"snapshotWrites",snapshotWrites},{"memoryBytes",memory},{"pageReads",nullptr},{"revision",revision},{"engine","DBX C++17"},{"version","1.0.0"},{"storageMode","Atomic JSON snapshots; indexes in memory"}};
  }
  json browse(const json& req){
    auto& t=table(req.at("table").get<std::string>());std::string search=lower(req.value("search",std::string("")));int sort=t.column(req.value("sort",t.columns[t.pk].name));bool desc=req.value("direction",std::string("asc"))=="desc";
    size_t page=std::max(1,req.value("page",1)),size=std::clamp(req.value("pageSize",25),1,100);std::vector<size_t> ids;
    std::string filterName=req.value("filterColumn",std::string("")),filterOp=req.value("filterOp",std::string("=")),filterText=req.value("filterValue",std::string(""));int filterCol=filterName.empty()?-1:t.column(filterName);json filterValue=filterText;
    if(filterCol>=0){
      if(filterOp!="="&&filterOp!="!="&&filterOp!=">="&&filterOp!="<="&&filterOp!="contains"&&filterOp!="null")throw std::runtime_error("Unsupported filter operator.");
      if(filterOp=="contains"&&t.columns[filterCol].type!="TEXT")throw std::runtime_error("Contains requires a TEXT column.");
      if(t.columns[filterCol].type!="TEXT"&&filterOp!="null"){try{size_t used=0;double value=std::stod(filterText,&used);if(used!=filterText.size()||!std::isfinite(value))throw std::runtime_error("invalid");filterValue=value;}catch(...){throw std::runtime_error("Enter a numeric filter value.");}}
    }
    for(size_t i=0;i<t.rows.size();++i){bool found=search.empty();for(auto& v:t.rows[i])if(lower(display(v)).find(search)!=std::string::npos){found=true;break;}
      if(found&&filterCol>=0){auto& value=t.rows[i][filterCol];if(filterOp=="null")found=value.is_null();else if(value.is_null())found=false;else if(filterOp=="contains")found=lower(display(value)).find(lower(filterText))!=std::string::npos;else{int cmp=compare(value,filterValue);found=filterOp=="="?cmp==0:filterOp=="!="?cmp!=0:filterOp==">="?cmp>=0:cmp<=0;}}
      if(found)ids.push_back(i);
    }
    std::stable_sort(ids.begin(),ids.end(),[&](size_t a,size_t b){int cmp=compare(t.rows[a][sort],t.rows[b][sort]);return desc?cmp>0:cmp<0;});
    json rows=json::array();size_t start=(page-1)*size;for(size_t i=start;i<ids.size()&&i-start<size;++i)rows.push_back(t.rows[ids[i]]);
    return {{"ok",true},{"columns",t.schema()},{"rows",rows},{"total",ids.size()},{"page",page},{"pageSize",size},{"table",t.name},{"primaryKey",t.columns[t.pk].name}};
  }
  json inspect(const json& req){
    auto type=req.value("structure",std::string("bplus"));if(type=="lru")return cache.snapshot();
    auto& t=table(req.at("table").get<std::string>());std::string colName=req.value("column",t.columns[t.pk].name);int col=t.column(colName);json result;
    if(type=="bplus"||type=="skip"||type=="heap"){if(t.columns[col].type=="TEXT")throw std::runtime_error("Choose a numeric column for this structure.");}
    if(type=="trie"&&t.columns[col].type!="TEXT")throw std::runtime_error("Choose a TEXT column for the Trie.");
    if(type=="bplus")result=t.indexes[col]->tree.snapshot();
    else if(type=="skip")result=t.indexes[col]->skip.snapshot();
    else if(type=="trie")result=t.indexes[col]->trie.snapshot();
    else if(type=="bloom"){
      std::string input=req.value("input",std::string(""));std::string key;
      if(!input.empty()){json value;if(t.columns[t.pk].type=="TEXT")value=input;else{try{size_t used=0;auto n=std::stoll(input,&used);if(used!=input.size())throw std::runtime_error("invalid");value=n;}catch(...){throw std::runtime_error("Enter an integer primary key.");}}key=keyOf(value);}
      result=t.bloom.snapshot(key);result["column"]=t.columns[t.pk].name;
    }
    else if(type=="hash"){
      json buckets=json::array();size_t shown=0;
      for(size_t b=0;b<t.hash.bucket_count()&&shown<16;++b){if(!t.hash.bucket_size(b))continue;json entries=json::array();size_t total=t.hash.bucket_size(b);for(auto it=t.hash.begin(b);it!=t.hash.end(b)&&entries.size()<6;++it)entries.push_back({{"key",t.rows[it->second][t.pk]},{"row",it->second}});buckets.push_back({{"bucket",b},{"entries",entries},{"total",total}});++shown;}
      result={{"buckets",buckets},{"bucketCount",t.hash.bucket_count()},{"size",t.hash.size()},{"loadFactor",t.hash.load_factor()},{"column",t.columns[t.pk].name},{"sampled",t.hash.size()>shown}};
    }else if(type=="heap")result=heap(t,col,std::clamp(req.value("k",5),1,15));
    else throw std::runtime_error("Unknown data structure.");
    result["table"]=t.name;result["column"]=result.value("column",colName);result["recordCount"]=t.rows.size();result["source"]="Live C++ engine";return result;
  }
  json seed(){
    if(tables.count("students"))throw std::runtime_error("Students already exists. Sample loading never overwrites existing tables.");
    Table t;t.name="Students";t.columns={{"ID","INT",true,true},{"Name","TEXT",false,true},{"Department","TEXT",false,true},{"Marks","REAL",false,true},{"Email","TEXT",false,false}};
    std::vector<std::string> names={"Ananya Sharma","Arjun Mehta","Anika Patel","Rohan Gupta","Priya Nair","Aditya Rao","Sneha Iyer","Vikram Singh","Aditi Joshi","Karan Desai","Ishita Das","Rahul Kumar","Ansh Verma","Meera Shah","Neha Reddy","Dev Malhotra","Anjali Bose","Riya Kapoor","Kabir Sethi","Sana Khan","Aarav Jain","Diya Menon","Nikhil Bhat","Tara Roy"};
    std::vector<std::string> departments={"Computer Science","Mathematics","Physics","Electronics"};
    for(size_t i=0;i<names.size();++i)t.rows.push_back({101+i,names[i],departments[i%departments.size()],static_cast<double>(62+(i*7)%37),lower(names[i].substr(0,names[i].find(' ')))+"@dbx.example"});
    t.rebuild();tables.emplace("students",std::move(t));try{save();}catch(...){tables.erase("students");throw;}cache.clear();return {{"ok",true},{"message","24 sample records loaded into the real Students table."},{"records",24}};
  }
};

static json benchmark(size_t n){
  if(n!=1000&&n!=10000&&n!=50000&&n!=100000&&n!=500000)throw std::runtime_error("Unsupported benchmark dataset size.");
  auto build=Clock::now();std::vector<int> ids(n);std::iota(ids.begin(),ids.end(),1);std::vector<std::string> names;names.reserve(n);std::unordered_map<int,size_t> hash;hash.reserve(n);BPlusTree tree;Trie trie;
  for(size_t i=0;i<n;++i){hash[static_cast<int>(i+1)]=i;tree.add(static_cast<double>(i+1),i);names.push_back((i%20==0?"An":"Student")+std::to_string(i+1));trie.add(names.back(),i);}
  double buildMs=elapsed(build);volatile size_t checksum=0;
  // Each sample averages 20 operations. Run 7 samples and report median/p95.
  auto measure=[&](const std::function<size_t(int)>& fn){for(int i=0;i<5;++i)checksum+=fn(i);std::vector<double> samples;for(int s=0;s<7;++s){auto start=Clock::now();for(int i=0;i<20;++i)checksum+=fn(i+s*20);samples.push_back(elapsed(start)/20.0);}std::sort(samples.begin(),samples.end());return json{{"medianMs",samples[3]},{"p95Ms",samples[6]},{"samples",7},{"operationsPerSample",20}};};
  auto target=[&](int i){return static_cast<int>((static_cast<uint64_t>(i+17)*7919)%n)+1;};
  json exactLinear=measure([&](int i){int id=target(i);for(size_t j=0;j<n;++j)if(ids[j]==id)return j+1;return size_t(0);});
  json exactHash=measure([&](int i){auto it=hash.find(target(i));return it==hash.end()?size_t(0):it->second+1;});
  json rangeLinear=measure([&](int i){int lo=target(i),hi=lo+std::max(1,static_cast<int>(n/100));std::vector<size_t> found;for(size_t row=0;row<n;++row)if(ids[row]>=lo&&ids[row]<=hi)found.push_back(row);return found.size();});
  json rangeTree=measure([&](int i){int lo=target(i);return tree.range(lo,lo+std::max<size_t>(1,n/100)).size();});
  json prefixLinear=measure([&](int){std::vector<size_t> found;for(size_t row=0;row<n;++row)if(names[row].rfind("An",0)==0)found.push_back(row);return found.size();});
  json prefixTrie=measure([&](int){return trie.prefix("An").size();});
  return {{"ok",true},{"benchmarkVersion",2},{"records",n},{"buildMs",buildMs},{"exact",{{"linear",exactLinear},{"hash",exactHash}}},{"range",{{"linear",rangeLinear},{"bplus",rangeTree}}},{"prefix",{{"linear",prefixLinear},{"trie",prefixTrie}}},{"checksum",static_cast<size_t>(checksum)},{"method","Isolated synthetic in-memory data; both linear/indexed paths collect matches; 5 warm-ups, 7 samples × 20 queries; median and p95; index build excluded."}};
}

int main(int argc,char** argv){
  std::ios::sync_with_stdio(false);std::cin.tie(nullptr);
  try{
    fs::path dir=argc>1?fs::path(argv[1]):fs::path("data");Engine engine(dir);std::string line;
    while(std::getline(std::cin,line)){
      json out,id=nullptr;
      try{auto req=json::parse(line);id=req.value("id",json(nullptr));auto action=req.value("action",std::string("query"));
        if(action=="query")out=engine.query(req.at("sql").get<std::string>(),req.value("strategy",std::string("auto")));
        else if(action=="tables")out={{"ok",true},{"tables",engine.catalog()}};
        else if(action=="stats")out=engine.stats();
        else if(action=="browse")out=engine.browse(req);
        else if(action=="inspect")out=engine.inspect(req);
        else if(action=="seed")out=engine.seed();
        else if(action=="benchmark")out=benchmark(req.value("records",1000));
        else throw std::runtime_error("Unknown engine action.");
      }catch(const std::exception& e){out={{"ok",false},{"error",e.what()}};}
      out["id"]=id;std::cout<<out.dump(-1,' ',false,json::error_handler_t::replace)<<'\n'<<std::flush;
    }
  }catch(const std::exception& e){std::cerr<<"DBX startup error: "<<e.what()<<'\n';return 1;}
  return 0;
}
