/* Native Win32 dashboard. All UI behavior is authored in C, with no web
 * runtime. */
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include "dbx.h"
#include <stdlib.h>
#include <string.h>
#include <windows.h>

enum {
  ID_SQL = 100,
  ID_OUTPUT,
  ID_RUN,
  ID_EXPLAIN,
  ID_COMPARE,
  ID_TXLIST,
  ID_BEGIN,
  ID_COMMIT,
  ID_ROLLBACK,
  ID_SEED,
  ID_CHECKPOINT,
  ID_VACUUM,
  ID_OVERVIEW,
  ID_TABLES,
  ID_INDEXES,
  ID_PAGES,
  ID_VERSIONS,
  ID_BENCH,
  ID_JOIN_DEMO,
  ID_MVCC_DEMO,
  ID_RECOVERY_DEMO,
  ID_PAGE_DEMO,
  ID_SAVE,
  ID_STRATEGY,
  ID_PLAN
};
static DbxEngine *engine;
static DbxResult last;
static int selected_tx;
static HWND window, editor, output, txlist, strategy, status, plan_window;
static HFONT font, mono, titlefont;
static HBRUSH background, control_background;
static HWND controls[40];
static int ncontrols;
static const char *example =
    "SELECT s.Name, d.DepartmentName, s.Marks\r\nFROM Students AS s JOIN "
    "Departments AS d\r\nON s.DepartmentID = d.ID\r\nWHERE s.Marks >= 80 ORDER "
    "BY s.ID;";
static wchar_t *wide(const char *text) {
  int n = MultiByteToWideChar(CP_UTF8, 0, text, -1, NULL, 0);
  if (!n)
    return NULL;
  wchar_t *out = dbx_alloc((size_t)n, sizeof *out);
  if (out)
    MultiByteToWideChar(CP_UTF8, 0, text, -1, out, n);
  return out;
}
static void plan_box(HDC dc, int x, int y, int width, int height,
                     const char *text) {
  RECT box = {x, y, x + width, y + height};
  HBRUSH fill = CreateSolidBrush(RGB(22, 43, 48));
  HPEN border = CreatePen(PS_SOLID, 1, RGB(99, 187, 159));
  HGDIOBJ old_brush = SelectObject(dc, fill),
          old_pen = SelectObject(dc, border);
  RoundRect(dc, box.left, box.top, box.right, box.bottom, 12, 12);
  box.left += 12;
  box.right -= 12;
  wchar_t *value = wide(text);
  if (value) {
    DrawTextW(dc, value, -1, &box, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
    free(value);
  }
  SelectObject(dc, old_brush);
  SelectObject(dc, old_pen);
  DeleteObject(fill);
  DeleteObject(border);
}
static void plan_line(HDC dc, int x1, int y1, int x2, int y2) {
  MoveToEx(dc, x1, y1, NULL);
  LineTo(dc, x2, y2);
}
static LRESULT CALLBACK plan_procedure(HWND handle, UINT event, WPARAM wp,
                                       LPARAM lp) {
  if (event == WM_PAINT) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(handle, &ps);
    RECT client;
    GetClientRect(handle, &client);
    FillRect(dc, &client, background);
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, font);
    SetTextColor(dc, RGB(215, 235, 230));
    int width = client.right, center = width / 2;
    HPEN edge = CreatePen(PS_SOLID, 2, RGB(103, 142, 160));
    HGDIOBJ previous = SelectObject(dc, edge);
    plan_line(dc, center, 125, center, 170);
    int joined = last.plan_sides == 2;
    plan_line(dc, center, 260, joined ? width / 4 : center, 310);
    if (joined)
      plan_line(dc, center, 260, width * 3 / 4, 310);
    plan_line(dc, joined ? width / 4 : center, 410, center, 465);
    if (joined)
      plan_line(dc, width * 3 / 4, 410, center, 465);
    char text[256];
    snprintf(text, sizeof text, "Projection%s\n%zu returned / %zu matched",
             last.sorted ? " + stable merge sort" : "", last.count,
             last.matched);
    plan_box(dc, center - 160, 35, 320, 90, text);
    snprintf(
        text, sizeof text,
        "%s\nEstimated %.1f rows | actual %zu\n%llu comparisons; %llu probes",
        last.algorithm, last.estimated_rows, last.matched,
        (unsigned long long)last.comparisons,
        (unsigned long long)last.hash_probes);
    plan_box(dc, center - 190, 170, 380, 90, text);
    for (int side = 0; side < last.plan_sides; side++) {
      int x = joined ? (side ? width * 3 / 4 : width / 4) : center;
      snprintf(text, sizeof text,
               "%s filter / access path\nInput %zu | estimated %.1f\nActual "
               "after filter %zu",
               side ? "Right" : "Left", last.input_rows[side],
               last.estimated_inputs[side], last.filtered_rows[side]);
      plan_box(dc, x - 160, 310, 320, 100, text);
    }
    plan_box(dc, center - 200, 465, 400, 85,
             "MVCC snapshot + own staged writes\nFilter predicates are pushed "
             "below JOIN\nBase data flows upward to the result");
    RECT note = {24, 575, width - 24, client.bottom - 12};
    const wchar_t *caption =
        L"Measured execution plan. Cost units are heuristic and exclude "
        L"snapshot materialization, filter-index preparation, projection and "
        L"sorting. Cache hits retain the original plan.";
    DrawTextW(dc, caption, -1, &note, DT_CENTER | DT_WORDBREAK);
    SelectObject(dc, previous);
    DeleteObject(edge);
    EndPaint(handle, &ps);
    return 0;
  }
  if (event == WM_DESTROY) {
    plan_window = NULL;
    return 0;
  }
  return DefWindowProcW(handle, event, wp, lp);
}
static char *utf8(HWND handle) {
  int n = GetWindowTextLengthW(handle);
  wchar_t *text = dbx_alloc((size_t)n + 1, sizeof *text);
  if (!text)
    return NULL;
  GetWindowTextW(handle, text, n + 1);
  int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
  char *out = dbx_alloc((size_t)size, 1);
  if (out)
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out, size, NULL, NULL);
  free(text);
  return out;
}
static void set_utf8(HWND handle, const char *text) {
  wchar_t *w = wide(text);
  if (w) {
    SetWindowTextW(handle, w);
    free(w);
  }
}
static void show_report(FILE *f) {
  if (!f) {
    MessageBoxW(window, L"Cannot allocate a report file.", L"DBX",
                MB_OK | MB_ICONERROR);
    return;
  }
  fflush(f);
  long length = ftell(f);
  if (length < 0 || length > 1024 * 1024) {
    fclose(f);
    set_utf8(output, "Report exceeded the 1 MB display limit.");
    return;
  }
  rewind(f);
  char *raw = dbx_alloc((size_t)length + 1, 1);
  char *text = dbx_alloc((size_t)length * 2 + 1, 1);
  if (!raw || !text) {
    free(raw);
    free(text);
    fclose(f);
    return;
  }
  size_t n = fread(raw, 1, (size_t)length, f), j = 0;
  for (size_t i = 0; i < n; i++) {
    if (raw[i] == '\n' && (i == 0 || raw[i - 1] != '\r'))
      text[j++] = '\r';
    text[j++] = raw[i];
  }
  set_utf8(output, text);
  free(raw);
  free(text);
  fclose(f);
  SendMessageW(output, EM_SETSEL, 0, 0);
  SendMessageW(output, EM_SCROLLCARET, 0, 0);
}
static void refresh_transactions(void) {
  SendMessageW(txlist, CB_RESETCONTENT, 0, 0);
  SendMessageW(txlist, CB_ADDSTRING, 0, (LPARAM)L"Autocommit");
  SendMessageW(txlist, CB_SETITEMDATA, 0, 0);
  int selection = 0;
  for (int i = 0; i < 16; i++)
    if (engine->transactions[i].active) {
      wchar_t label[100];
      swprintf(label, 100, L"T%d | snapshot %llu", engine->transactions[i].id,
               (unsigned long long)engine->transactions[i].snapshot);
      LRESULT at = SendMessageW(txlist, CB_ADDSTRING, 0, (LPARAM)label);
      SendMessageW(txlist, CB_SETITEMDATA, (WPARAM)at,
                   (LPARAM)engine->transactions[i].id);
      if (engine->transactions[i].id == selected_tx)
        selection = (int)at;
    }
  SendMessageW(txlist, CB_SETCURSEL, (WPARAM)selection, 0);
  if (!selection)
    selected_tx = 0;
  char label[300];
  snprintf(label, sizeof label,
           "C17 engine  |  revision %llu  |  T%d  |  WAL %llu bytes  |  local "
           "native application",
           (unsigned long long)engine->db.revision, selected_tx,
           (unsigned long long)engine->wal_bytes);
  set_utf8(status, label);
}
static const char *chosen_strategy(void) {
  const char *names[] = {"auto", "linear", "skip", "nested", "hash"};
  LRESULT i = SendMessageW(strategy, CB_GETCURSEL, 0, 0);
  return i >= 0 && i < 5 ? names[i] : "auto";
}
static void run_query(int explain) {
  char *sql = utf8(editor);
  if (!sql)
    return;
  char *statement = sql;
  if (explain) {
    size_t n = strlen(sql) + 32;
    statement = dbx_alloc(n, 1);
    if (!statement) {
      free(sql);
      return;
    }
    snprintf(statement, n, "EXPLAIN ANALYZE %s", sql);
  }
  dbx_result_free(&last);
  dbx_execute(engine, selected_tx, statement, chosen_strategy(), &last);
  if (last.ok) {
    if (last.transaction_id)
      selected_tx = last.transaction_id;
    if (selected_tx && !dbx_transaction(engine, selected_tx))
      selected_tx = 0;
  }
  FILE *f = tmpfile();
  if (f) {
    dbx_result_print(&last, f);
    show_report(f);
  }
  if (statement != sql)
    free(statement);
  free(sql);
  refresh_transactions();
  if (plan_window)
    InvalidateRect(plan_window, NULL, TRUE);
}
static HWND control(const wchar_t *class_name, const wchar_t *text, DWORD style,
                    int id) {
  HWND handle = CreateWindowExW(
      !wcscmp(class_name, L"EDIT") ? WS_EX_CLIENTEDGE : 0, class_name, text,
      WS_CHILD | WS_VISIBLE | style, 0, 0, 100, 30, window, (HMENU)(INT_PTR)id,
      GetModuleHandleW(NULL), NULL);
  if (handle) {
    SendMessageW(handle, WM_SETFONT, (WPARAM)font, TRUE);
    if (ncontrols < 40)
      controls[ncontrols++] = handle;
  }
  return handle;
}
static void layout(void) {
  RECT r;
  GetClientRect(window, &r);
  int width = r.right, height = r.bottom;
  MoveWindow(editor, 22, 170, width - 44, 140, TRUE);
  int ids[] = {ID_RUN, ID_EXPLAIN, ID_COMPARE, ID_SEED, ID_SAVE};
  for (int i = 0; i < 5; i++)
    MoveWindow(GetDlgItem(window, ids[i]), 22 + i * 145, 320, 137, 32, TRUE);
  MoveWindow(strategy, width - 185, 320, 163, 180, TRUE);
  MoveWindow(GetDlgItem(window, ID_PLAN), 747, 320, 137, 32, TRUE);
  MoveWindow(txlist, 22, 365, 220, 200, TRUE);
  MoveWindow(GetDlgItem(window, ID_BEGIN), 252, 365, 130, 30, TRUE);
  MoveWindow(GetDlgItem(window, ID_COMMIT), 392, 365, 130, 30, TRUE);
  MoveWindow(GetDlgItem(window, ID_ROLLBACK), 532, 365, 130, 30, TRUE);
  MoveWindow(GetDlgItem(window, ID_CHECKPOINT), 672, 365, 125, 30, TRUE);
  MoveWindow(GetDlgItem(window, ID_VACUUM), 807, 365, 120, 30, TRUE);
  MoveWindow(output, 22, 410, width - 44, height - 460, TRUE);
  MoveWindow(status, 22, height - 37, width - 44, 22, TRUE);
  int nav[] = {ID_OVERVIEW, ID_TABLES,   ID_INDEXES,
               ID_PAGES,    ID_VERSIONS, ID_BENCH};
  for (int i = 0; i < 6; i++)
    MoveWindow(GetDlgItem(window, nav[i]), 22 + i * 151, 78, 143, 30, TRUE);
  int demos[] = {ID_JOIN_DEMO, ID_MVCC_DEMO, ID_RECOVERY_DEMO, ID_PAGE_DEMO};
  for (int i = 0; i < 4; i++)
    MoveWindow(GetDlgItem(window, demos[i]), 22 + i * 190, 119, 182, 28, TRUE);
  InvalidateRect(window, NULL, TRUE);
}
static void message(const char *text) { set_utf8(output, text); }
static LRESULT CALLBACK procedure(HWND handle, UINT event, WPARAM wp,
                                  LPARAM lp) {
  switch (event) {
  case WM_CREATE: {
    window = handle;
    background = CreateSolidBrush(RGB(12, 17, 26));
    control_background = CreateSolidBrush(RGB(20, 28, 39));
    font = CreateFontW(17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    mono = CreateFontW(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
    titlefont =
        CreateFontW(28, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                    CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    control(L"BUTTON", L"Overview", BS_PUSHBUTTON, ID_OVERVIEW);
    control(L"BUTTON", L"Tables / schemas", BS_PUSHBUTTON, ID_TABLES);
    control(L"BUTTON", L"Indexes / statistics", BS_PUSHBUTTON, ID_INDEXES);
    control(L"BUTTON", L"Pages / buffer", BS_PUSHBUTTON, ID_PAGES);
    control(L"BUTTON", L"MVCC versions", BS_PUSHBUTTON, ID_VERSIONS);
    control(L"BUTTON", L"Benchmark 10K", BS_PUSHBUTTON, ID_BENCH);
    control(L"BUTTON", L"Compare JOIN demo", BS_PUSHBUTTON, ID_JOIN_DEMO);
    control(L"BUTTON", L"MVCC conflict demo", BS_PUSHBUTTON, ID_MVCC_DEMO);
    control(L"BUTTON", L"WAL recovery demo", BS_PUSHBUTTON, ID_RECOVERY_DEMO);
    control(L"BUTTON", L"Page buffer demo", BS_PUSHBUTTON, ID_PAGE_DEMO);
    editor = control(L"EDIT", L"",
                     ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN |
                         WS_VSCROLL | WS_TABSTOP,
                     ID_SQL);
    SendMessageW(editor, WM_SETFONT, (WPARAM)mono, TRUE);
    SendMessageW(editor, EM_SETLIMITTEXT, 8191, 0);
    set_utf8(editor, example);
    control(L"BUTTON", L"Run SQL", BS_DEFPUSHBUTTON, ID_RUN);
    control(L"BUTTON", L"Explain / analyze", BS_PUSHBUTTON, ID_EXPLAIN);
    control(L"BUTTON", L"Compare plans", BS_PUSHBUTTON, ID_COMPARE);
    control(L"BUTTON", L"Load sample data", BS_PUSHBUTTON, ID_SEED);
    control(L"BUTTON", L"Export result CSV", BS_PUSHBUTTON, ID_SAVE);
    control(L"BUTTON", L"Plan diagram", BS_PUSHBUTTON, ID_PLAN);
    strategy = control(L"COMBOBOX", L"",
                       CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, ID_STRATEGY);
    const wchar_t *strategies[] = {L"Automatic plan", L"Linear filter",
                                   L"Skip List filter", L"Nested-loop JOIN",
                                   L"Hash JOIN"};
    for (int i = 0; i < 5; i++)
      SendMessageW(strategy, CB_ADDSTRING, 0, (LPARAM)strategies[i]);
    SendMessageW(strategy, CB_SETCURSEL, 0, 0);
    txlist = control(L"COMBOBOX", L"",
                     CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, ID_TXLIST);
    control(L"BUTTON", L"New transaction", BS_PUSHBUTTON, ID_BEGIN);
    control(L"BUTTON", L"Commit", BS_PUSHBUTTON, ID_COMMIT);
    control(L"BUTTON", L"Rollback", BS_PUSHBUTTON, ID_ROLLBACK);
    control(L"BUTTON", L"Checkpoint", BS_PUSHBUTTON, ID_CHECKPOINT);
    control(L"BUTTON", L"Vacuum", BS_PUSHBUTTON, ID_VACUUM);
    output = control(L"EDIT", L"",
                     ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL |
                         ES_AUTOHSCROLL | WS_VSCROLL | WS_HSCROLL,
                     ID_OUTPUT);
    SendMessageW(output, WM_SETFONT, (WPARAM)mono, TRUE);
    SendMessageW(output, EM_SETLIMITTEXT, 1024 * 1024, 0);
    status = control(L"STATIC", L"", SS_LEFT, 0);
    refresh_transactions();
    FILE *f = tmpfile();
    if (f) {
      dbx_stats(engine, f);
      fprintf(f, "\nGET STARTED\nClick Load sample data, then Run SQL to "
                 "execute the JOIN above.\nSelect two transactions to "
                 "demonstrate repeatable reads and write conflicts.\nIsolated "
                 "demos do not change your working database.\nThe SQL box "
                 "executes exactly one statement at a time.\n");
      show_report(f);
    }
    layout();
    return 0;
  }
  case WM_GETMINMAXINFO: {
    MINMAXINFO *info = (MINMAXINFO *)lp;
    info->ptMinTrackSize.x = 1160;
    info->ptMinTrackSize.y = 760;
    return 0;
  }
  case WM_SIZE:
    if (editor)
      layout();
    return 0;
  case WM_ERASEBKGND: {
    RECT r;
    GetClientRect(handle, &r);
    FillRect((HDC)wp, &r, background);
    return 1;
  }
  case WM_CTLCOLORSTATIC:
  case WM_CTLCOLOREDIT: {
    HDC dc = (HDC)wp;
    SetTextColor(dc, RGB(211, 230, 236));
    SetBkColor(dc, RGB(20, 28, 39));
    return (LRESULT)control_background;
  }
  case WM_PAINT: {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(handle, &ps);
    SelectObject(dc, titlefont);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(113, 229, 184));
    const wchar_t *heading = L"DBX 2.0  /  C DATABASE WORKBENCH";
    TextOutW(dc, 22, 20, heading, (int)wcslen(heading));
    SelectObject(dc, font);
    SetTextColor(dc, RGB(159, 177, 194));
    const wchar_t *features = L"Optimizer  /  MVCC  /  WAL  /  Page storage";
    TextOutW(dc, 560, 30, features, (int)wcslen(features));
    EndPaint(handle, &ps);
    return 0;
  }
  case WM_COMMAND: {
    int id = LOWORD(wp);
    if (id == ID_TXLIST && HIWORD(wp) == CBN_SELCHANGE) {
      LRESULT at = SendMessageW(txlist, CB_GETCURSEL, 0, 0);
      selected_tx = (int)SendMessageW(txlist, CB_GETITEMDATA, (WPARAM)at, 0);
      refresh_transactions();
      return 0;
    }
    if (HIWORD(wp) != BN_CLICKED)
      return 0;
    SetCursor(LoadCursorW(NULL, IDC_WAIT));
    FILE *f = NULL;
    if (id == ID_RUN || id == ID_EXPLAIN)
      run_query(id == ID_EXPLAIN);
    else if (id == ID_COMPARE) {
      char *sql = utf8(editor);
      if (sql) {
        f = tmpfile();
        if (f) {
          dbx_compare_plans(engine, selected_tx, sql, f);
          show_report(f);
        }
        free(sql);
      }
    } else if (id == ID_PLAN) {
      if (!last.ok || !last.plan_sides)
        message("Run a SELECT first, then open its measured plan diagram.");
      else if (plan_window) {
        InvalidateRect(plan_window, NULL, TRUE);
        ShowWindow(plan_window, SW_SHOWNORMAL);
      } else
        plan_window = CreateWindowExW(
            WS_EX_TOOLWINDOW, L"DBXCPlan", L"DBX - Measured execution plan",
            WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE, CW_USEDEFAULT,
            CW_USEDEFAULT, 860, 720, window, NULL, GetModuleHandleW(NULL),
            NULL);
    } else if (id == ID_SEED) {
      if (dbx_seed(engine))
        message("Loaded 24 Students and 4 Departments. Run the example JOIN "
                "above.");
      else
        message(engine->error);
    } else if (id == ID_BEGIN) {
      int tx = dbx_begin(engine);
      if (tx) {
        selected_tx = tx;
        message("New snapshot transaction selected. Use the selector to switch "
                "between transactions. Writes are staged until Commit.");
      } else
        message(engine->error);
    } else if (id == ID_COMMIT || id == ID_ROLLBACK) {
      if (!selected_tx)
        message("Select an active transaction first.");
      else if (id == ID_COMMIT ? dbx_commit(engine, selected_tx)
                               : dbx_rollback(engine, selected_tx)) {
        selected_tx = 0;
        message(id == ID_COMMIT
                    ? "Transaction committed. Its WAL commit marker is durable."
                    : "Transaction rolled back; staged changes discarded.");
      } else
        message(engine->error);
    } else if (id == ID_CHECKPOINT || id == ID_VACUUM) {
      int ok =
          id == ID_CHECKPOINT ? dbx_checkpoint(engine) : dbx_vacuum(engine);
      message(ok ? "Checkpoint installed. Committed data is now in fixed-size "
                   "pages; WAL was reset. Active snapshots remain valid."
                 : engine->error);
    } else if (id == ID_SAVE) {
      char path[640];
      snprintf(path, sizeof path, "%s/dbx-export.csv", engine->directory);
      if (dbx_result_csv(&last, path))
        message("Last returned result exported to data/dbx-export.csv in the C "
                "project folder.");
      else
        message("Run a SELECT first. Export writes all returned rows, "
                "including those beyond the preview.");
    } else {
      f = tmpfile();
      if (f) {
        if (id == ID_OVERVIEW)
          dbx_stats(engine, f);
        else if (id == ID_TABLES)
          dbx_tables(engine, f);
        else if (id == ID_PAGES)
          dbx_pages(engine, f);
        else if (id == ID_VERSIONS)
          dbx_versions(engine, f);
        else if (id == ID_INDEXES) {
          dbx_tables(engine, f);
          for (int ti = 0; ti < engine->db.ntables; ti++) {
            DbxTable *t = &engine->db.tables[ti];
            for (int c = 0; c < t->ncols; c++) {
              fprintf(
                  f,
                  "\n----------------------------------------------------\n");
              dbx_inspect(engine, t->name, t->cols[c].name, f);
            }
          }
        } else if (id == ID_BENCH)
          dbx_benchmark(f, 10000);
        else if (id == ID_JOIN_DEMO)
          dbx_demo(engine, "joins", f);
        else if (id == ID_MVCC_DEMO)
          dbx_demo(engine, "mvcc", f);
        else if (id == ID_RECOVERY_DEMO)
          dbx_demo(engine, "recovery", f);
        else if (id == ID_PAGE_DEMO)
          dbx_demo(engine, "pages", f);
        show_report(f);
      }
    }
    refresh_transactions();
    SetCursor(LoadCursorW(NULL, IDC_ARROW));
    return 0;
  }
  case WM_CLOSE: {
    int active = 0;
    for (int i = 0; i < 16; i++)
      active += engine->transactions[i].active;
    if (active && MessageBoxW(handle,
                              L"Exit and discard active uncommitted "
                              L"transactions? Committed writes remain saved.",
                              L"DBX", MB_YESNO | MB_ICONQUESTION) != IDYES)
      return 0;
    DestroyWindow(handle);
    return 0;
  }
  case WM_DESTROY:
    DeleteObject(font);
    DeleteObject(mono);
    DeleteObject(titlefont);
    DeleteObject(background);
    DeleteObject(control_background);
    PostQuitMessage(0);
    return 0;
  }
  return DefWindowProcW(handle, event, wp, lp);
}
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR command,
                    int show) {
  (void)previous;
  (void)command;
  engine = dbx_alloc(1, sizeof *engine);
  if (!engine)
    return 1;
  char directory[512], module[512];
  GetModuleFileNameA(NULL, module, sizeof module);
  char *slash = strrchr(module, '\\');
  if (slash)
    *slash = 0;
  slash = strrchr(module, '\\');
  if (slash)
    *slash = 0;
  snprintf(directory, sizeof directory, "%s/data", module);
  if (!dbx_open(engine, directory)) {
    wchar_t *err = wide(engine->error);
    MessageBoxW(NULL, err ? err : L"Engine failed.", L"DBX startup",
                MB_OK | MB_ICONERROR);
    free(err);
    free(engine);
    return 1;
  }
  WNDCLASSW wc = {0};
  wc.lpfnWndProc = procedure;
  wc.hInstance = instance;
  wc.lpszClassName = L"DBXPureCWorkbench";
  wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
  if (!RegisterClassW(&wc)) {
    dbx_close(engine);
    free(engine);
    return 1;
  }
  WNDCLASSW plan_class = {0};
  plan_class.lpfnWndProc = plan_procedure;
  plan_class.hInstance = instance;
  plan_class.lpszClassName = L"DBXCPlan";
  plan_class.hCursor = LoadCursorW(NULL, IDC_ARROW);
  if (!RegisterClassW(&plan_class)) {
    dbx_close(engine);
    free(engine);
    return 1;
  }
  HWND handle = CreateWindowExW(
      0, wc.lpszClassName, L"DBX 2.0 - Pure C Database Workbench",
      WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1180, 900, NULL, NULL,
      instance, NULL);
  if (!handle) {
    dbx_close(engine);
    free(engine);
    return 1;
  }
  ShowWindow(handle, show);
  UpdateWindow(handle);
  MSG msg;
  while (GetMessageW(&msg, NULL, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  dbx_result_free(&last);
  dbx_close(engine);
  free(engine);
  return 0;
}
