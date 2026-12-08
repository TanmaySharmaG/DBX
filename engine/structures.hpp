#pragma once
#include "vendor/json.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <queue>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>
using json = nlohmann::json;

// An insertion-only B+ tree; table mutations rebuild indexes. Payloads only live in leaves.
class BPlusTree {
  struct Node {
    bool leaf;
    std::vector<double> keys;
    std::vector<std::vector<size_t>> values;
    std::vector<std::unique_ptr<Node>> children;
    Node* next = nullptr;
    explicit Node(bool l) : leaf(l) {}
  };
  static constexpr size_t order = 8;
  std::unique_ptr<Node> root = std::make_unique<Node>(true);
  struct Split { double key; std::unique_ptr<Node> right; };
  std::unique_ptr<Split> insert(Node* n, double key, size_t row) {
    auto it = std::lower_bound(n->keys.begin(), n->keys.end(), key);
    size_t pos = static_cast<size_t>(it - n->keys.begin());
    if (n->leaf) {
      if (it != n->keys.end() && *it == key) { n->values[pos].push_back(row); return nullptr; }
      n->keys.insert(it, key); n->values.insert(n->values.begin() + pos, {row});
    } else {
      pos = std::upper_bound(n->keys.begin(), n->keys.end(), key) - n->keys.begin();
      auto split = insert(n->children[pos].get(), key, row);
      if (!split) return nullptr;
      n->keys.insert(n->keys.begin() + pos, split->key);
      n->children.insert(n->children.begin() + pos + 1, std::move(split->right));
    }
    if (n->keys.size() < order) return nullptr;
    size_t mid = n->keys.size() / 2;
    auto right = std::make_unique<Node>(n->leaf);
    double separator = n->keys[mid];
    right->keys.assign(n->keys.begin() + mid + (n->leaf ? 0 : 1), n->keys.end());
    if (n->leaf) {
      right->values.assign(n->values.begin() + mid, n->values.end());
      n->values.resize(mid); right->next = n->next; n->next = right.get();
    } else {
      for (size_t i = mid + 1; i < n->children.size(); ++i) right->children.push_back(std::move(n->children[i]));
      n->children.resize(mid + 1);
    }
    n->keys.resize(mid);
    return std::make_unique<Split>(Split{separator, std::move(right)});
  }
  json describe(const Node* n, int depth, size_t& budget) const {
    if (!budget || depth > 4) return {{"truncated", true}};
    --budget;
    json out = {{"leaf", n->leaf}, {"keys", n->keys}, {"children", json::array()}};
    if (n->leaf) out["counts"] = json::array();
    if (n->leaf) for (auto& v : n->values) out["counts"].push_back(v.size());
    for (auto& child : n->children) { if (!budget) {out["truncated"] = true; break;} out["children"].push_back(describe(child.get(), depth + 1, budget)); }
    return out;
  }
public:
  void add(double key, size_t row) {
    auto split = insert(root.get(), key, row);
    if (split) {
      auto newRoot = std::make_unique<Node>(false);
      newRoot->keys.push_back(split->key); newRoot->children.push_back(std::move(root));
      newRoot->children.push_back(std::move(split->right)); root = std::move(newRoot);
    }
  }
  std::vector<size_t> range(double lo, double hi) const {
    std::vector<size_t> out;
    Node* n = root.get();
    while (!n->leaf) n = n->children[std::upper_bound(n->keys.begin(), n->keys.end(), lo) - n->keys.begin()].get();
    while (n) {
      for (size_t i = 0; i < n->keys.size(); ++i) {
        if (n->keys[i] > hi) return out;
        if (n->keys[i] >= lo) out.insert(out.end(), n->values[i].begin(), n->values[i].end());
      }
      n = n->next;
    }
    return out;
  }
  json snapshot() const { size_t budget = 40; return describe(root.get(), 0, budget); }
};

class Trie {
  struct Node { std::map<unsigned char, std::unique_ptr<Node>> children; std::vector<size_t> terminal; };
  Node root;
  void collect(const Node* n, std::vector<size_t>& out) const {
    out.insert(out.end(), n->terminal.begin(), n->terminal.end());
    for (const auto& child : n->children) collect(child.second.get(), out);
  }
  json describe(const Node* n, std::string prefix, size_t& budget) const {
    json out = {{"label", prefix.empty() ? "root" : prefix}, {"terminal", n->terminal.size()}, {"children", json::array()}};
    if (!budget) {out["truncated"] = true; return out;} --budget;
    for (auto& [ch, child] : n->children) { if (!budget) {out["truncated"] = true; break;} out["children"].push_back(describe(child.get(), prefix + static_cast<char>(ch), budget)); }
    return out;
  }
public:
  void add(const std::string& word, size_t row) { Node* n = &root; for (unsigned char ch : word) { auto& ptr = n->children[ch]; if (!ptr) ptr = std::make_unique<Node>(); n = ptr.get(); } n->terminal.push_back(row); }
  std::vector<size_t> prefix(const std::string& word) const { const Node* n = &root; for (unsigned char ch : word) { auto it = n->children.find(ch); if (it == n->children.end()) return {}; n = it->second.get(); } std::vector<size_t> out; collect(n, out); return out; }
  json snapshot() const { size_t budget = 65; return describe(&root, "", budget); }
};

class BloomFilter {
  std::vector<bool> bits;
  size_t count = 0;
  size_t hash(const std::string& s, size_t seed) const {
    uint64_t h = 1469598103934665603ULL + seed * 1099511628211ULL;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
    return h % bits.size();
  }
public:
  explicit BloomFilter(size_t n = 128) : bits(std::max<size_t>(128, n * 12), false) {}
  void add(const std::string& key) { for (size_t i = 0; i < 3; ++i) bits[hash(key,i)] = true; ++count; }
  bool maybe(const std::string& key) const { for (size_t i = 0; i < 3; ++i) if (!bits[hash(key,i)]) return false; return true; }
  json snapshot(const std::string& key = "") const {
    json sample = json::array(), positions = json::array();
    for (size_t i = 0; i < std::min<size_t>(bits.size(), 256); ++i) sample.push_back(static_cast<bool>(bits[i]));
    if (!key.empty()) for (size_t i = 0; i < 3; ++i) positions.push_back(hash(key,i));
    return {{"bits", sample}, {"bitCount", bits.size()}, {"setBits", std::count(bits.begin(), bits.end(), true)}, {"hashes", 3}, {"items", count}, {"positions", positions}, {"maybe", key.empty() ? json(nullptr) : json(maybe(key))}, {"falsePositiveEstimate", std::pow(1 - std::exp(-3.0 * count / bits.size()), 3)}};
  }
};

class SkipList {
  static constexpr int maxLevel = 6;
  struct Node { double key; std::vector<size_t> rows; std::array<Node*, maxLevel> next{}; int level; Node(double k,int l) : key(k),level(l) {} };
  std::vector<std::unique_ptr<Node>> owned;
  Node head{-INFINITY, maxLevel};
  std::mt19937 random{42};
public:
  void add(double key, size_t row) {
    std::array<Node*,maxLevel> update{}; Node* p = &head;
    for (int level = maxLevel - 1; level >= 0; --level) { while (p->next[level] && p->next[level]->key < key) p = p->next[level]; update[level] = p; }
    if (p->next[0] && p->next[0]->key == key) {p->next[0]->rows.push_back(row); return;}
    int level = 1; while (level < maxLevel && (random() & 1)) ++level;
    auto node = std::make_unique<Node>(key,level); node->rows.push_back(row);
    for (int i = 0; i < level; ++i) { node->next[i] = update[i]->next[i]; update[i]->next[i] = node.get(); }
    owned.push_back(std::move(node));
  }
  std::vector<size_t> range(double lo, double hi) const {
    const Node* p = &head; for (int level=maxLevel-1;level>=0;--level) while (p->next[level] && p->next[level]->key < lo) p = p->next[level];
    std::vector<size_t> out; p = p->next[0]; while (p && p->key <= hi) {out.insert(out.end(), p->rows.begin(), p->rows.end()); p = p->next[0];} return out;
  }
  json snapshot() const {
    json levels = json::array(); for (int i=maxLevel-1;i>=0;--i) {json keys=json::array(); const Node* p=head.next[i]; size_t count=0; while(p && count++<30) {keys.push_back(p->key);p=p->next[i];} levels.push_back({{"level",i},{"keys",keys},{"truncated",p!=nullptr}});} return {{"levels",levels},{"nodes",owned.size()}};
  }
};

class LRUCache {
  size_t capacity = 24;
  using Entry = std::pair<std::string,json>;
  std::list<Entry> entries;
  std::unordered_map<std::string, std::list<Entry>::iterator> index;
public:
  uint64_t hits=0, misses=0, evictions=0;
  bool get(const std::string& key, json& out) {auto it=index.find(key); if(it==index.end()){++misses;return false;} entries.splice(entries.begin(),entries,it->second);out=it->second->second;++hits;return true;}
  void put(const std::string& key,const json& value) {auto it=index.find(key);if(it!=index.end()){entries.erase(it->second);index.erase(it);}entries.emplace_front(key,value);index[key]=entries.begin();if(entries.size()>capacity){index.erase(entries.back().first);entries.pop_back();++evictions;}}
  void clear(){entries.clear();index.clear();}
  json snapshot()const{json items=json::array();for(auto& [key,value]:entries)items.push_back({{"query",key},{"rows",value.value("rowCount",0)}});return {{"entries",items},{"capacity",capacity},{"hits",hits},{"misses",misses},{"evictions",evictions},{"kind","query-result cache"}};}
};
