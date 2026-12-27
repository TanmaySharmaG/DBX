#ifndef DBX_JSON_H
#define DBX_JSON_H
#include <stddef.h>
typedef enum { J_NULL, J_BOOL, J_NUMBER, J_STRING, J_ARRAY, J_OBJECT } JType;
typedef struct Json {
  JType type;
  double number;
  char *string;
  char **keys;
  struct Json **items;
  size_t count, capacity;
} Json;
Json *j_parse(const char *text, char *error, size_t cap);
char *j_dump(const Json *value);
void j_free(Json *value);
Json *j_obj(void);
Json *j_arr(void);
Json *j_str(const char *text);
Json *j_num(double value);
Json *j_bool(int value);
Json *j_null(void);
int j_set(Json *object, const char *key, Json *value);
int j_add(Json *array, Json *value);
Json *j_get(const Json *object, const char *key);
const char *j_text(const Json *object, const char *key, const char *fallback);
double j_number(const Json *object, const char *key, double fallback);
int j_truth(const Json *object, const char *key, int fallback);
#endif
