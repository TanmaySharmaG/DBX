// Reuse the exact native engine and structures in the browser build.
#define main dbx_native_main
#include "main.cpp"
#undef main
#include <emscripten/emscripten.h>

static std::unique_ptr<Engine> browserEngine;
extern "C" {
EMSCRIPTEN_KEEPALIVE const char* dbx_init() {
  static std::string result;
  try { browserEngine = std::make_unique<Engine>("/data"); result = "{\"ok\":true}"; }
  catch (const std::exception& e) { result = json{{"ok",false},{"error",e.what()}}.dump(); }
  return result.c_str();
}
EMSCRIPTEN_KEEPALIVE const char* dbx_request(const char* input) {
  static std::string result;
  try {
    if (!browserEngine) throw std::runtime_error("Browser engine is not initialized.");
    auto req = json::parse(input); auto action = req.value("action",std::string("query")); json out;
    if(action=="query") out=browserEngine->query(req.at("sql").get<std::string>(),req.value("strategy",std::string("auto")));
    else if(action=="tables") out={{"ok",true},{"tables",browserEngine->catalog()}};
    else if(action=="stats") out=browserEngine->stats();
    else if(action=="browse") out=browserEngine->browse(req);
    else if(action=="inspect") out=browserEngine->inspect(req);
    else if(action=="seed") out=browserEngine->seed();
    else if(action=="benchmark") out=benchmark(req.value("records",1000));
    else throw std::runtime_error("Unknown engine action.");
    result=out.dump(-1,' ',false,json::error_handler_t::replace);
  } catch(const std::exception& e) { result=json{{"ok",false},{"error",e.what()}}.dump(); }
  return result.c_str();
}
}
