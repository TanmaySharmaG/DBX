/* Bootstrap this builder with any C17 compiler. No Node, Python, C++ or shell
 * script. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <direct.h>
#include <process.h>
#include <windows.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif
static int run(const char *compiler, const char *const *args) {
#ifdef _WIN32
  intptr_t status = _spawnv(_P_WAIT, compiler, args);
  return status == 0;
#else
  pid_t pid = fork();
  if (pid < 0)
    return 0;
  if (!pid) {
    execvp(compiler, (char *const *)args);
    perror(compiler);
    _Exit(127);
  }
  int status = 0;
  return waitpid(pid, &status, 0) == pid && WIFEXITED(status) &&
         WEXITSTATUS(status) == 0;
#endif
}
int main(int argc, char **argv) {
  char compiler[1024];
  const char *configured = getenv("CC");
  if (configured && *configured)
    snprintf(compiler, sizeof compiler, "%s", configured);
  else {
#ifdef _WIN32
    WIN32_FIND_DATAA found;
    HANDLE search = FindFirstFileA("../.tools/llvm-mingw-*", &found);
    if (search == INVALID_HANDLE_VALUE) {
      fprintf(stderr,
              "Set CC to the full path of a C17 clang.exe or gcc.exe.\n");
      return 1;
    }
    snprintf(compiler, sizeof compiler, "../.tools/%s/bin/clang.exe",
             found.cFileName);
    FindClose(search);
#else
    snprintf(compiler, sizeof compiler, "cc");
#endif
  }
#ifdef _WIN32
  _mkdir("build");
  const char *cli = "build/dbx.exe", *tests = "build/dbx-tests.exe";
#else
  mkdir("build", 0700);
  const char *cli = "build/dbx", *tests = "build/dbx-tests";
#endif
  int test_only = argc > 1 && !strcmp(argv[1], "test");
  const char *flags[] = {compiler,    "-std=c17",
                         "-O2",       "-Wall",
                         "-Wextra",   "-Wpedantic",
                         "-Werror",   "core.c",
                         "storage.c", "indexes.c",
                         "sql.c",     "inspect.c",
                         "demo.c",    test_only ? "tests.c" : "main.c",
                         "-o",        test_only ? tests : cli,
#ifndef _WIN32
                         "-lm",
#endif
                         NULL};
  printf("Building %s using C17 only.\n", test_only ? tests : cli);
  if (!run(compiler, flags))
    return 1;
#ifdef _WIN32
  if (!test_only) {
    const char *guiargs[] = {
        compiler,     "-std=c17",  "-O2",     "-Wall",     "-Wextra",
        "-Wpedantic", "-Werror",   "core.c",  "storage.c", "indexes.c",
        "sql.c",      "inspect.c", "demo.c",  "gui.c",     "-mwindows",
        "-municode",  "-luser32",  "-lgdi32", "-o",        "build/dbx-gui.exe",
        NULL};
    if (!run(compiler, guiargs))
      return 1;
  }
#endif
  if (test_only) {
    const char *args[] = {tests, NULL};
    return run(tests, args) ? 0 : 1;
  }
  puts("Built successfully. Run build/dbx-gui.exe on Windows, or build/dbx "
       "--help.");
  return 0;
}
