// WatchRAID - watch side
// Main menu -> Overview / Docker / VMs / Disks
// Overview: SELECT refreshes (it also refreshes itself every minute).
// Lists: SELECT on a container or VM to start/stop it, hold SELECT to refresh.

#include <pebble.h>

#define MAX_ITEMS 32
#define NAME_LEN 28
#define STATUS_LEN 24
#define ROW_H 52
#define HEADER_H 28
#define OVERVIEW_REFRESH_MS 60000
#define RETRY_MS 500
#define MAX_TRIES 3

enum { REQ_OVERVIEW = 0, REQ_DOCKER = 1, REQ_VMS = 2, REQ_DISKS = 3 };
enum { ACT_STOP = 0, ACT_START = 1 };
// Item / array state, sent by the phone. Drawn as the LED dot.
enum { ST_OFF = 0, ST_OK = 1, ST_WARN = 2, ST_ERR = 3 };

// ---------- Palette ----------
// Dark panel, quiet greys, one accent (Unraid orange). Colour lives in the LEDs and bars.
#define C_BG        GColorBlack
#define C_TEXT      GColorWhite
#define C_TEXT2     PBL_IF_COLOR_ELSE(GColorLightGray, GColorWhite)
#define C_LINE      PBL_IF_COLOR_ELSE(GColorDarkGray, GColorWhite)
#define C_TRACK     PBL_IF_COLOR_ELSE(GColorDarkGray, GColorBlack)
#define C_ACCENT    PBL_IF_COLOR_ELSE(GColorOrange, GColorWhite)
#define C_HILITE    PBL_IF_COLOR_ELSE(GColorDarkGray, GColorWhite)

#define INSET PBL_IF_ROUND_ELSE(28, 12)

typedef struct {
  char name[NAME_LEN];
  char status[STATUS_LEN];
  uint8_t state;
} Item;

typedef struct {
  bool loaded;
  uint8_t array_state;
  char array_text[20];
  int used_pct;
  char capacity[32];
  int cpu;
  int ram;
  char uptime[16];
  char parity[32];
  int alerts;
  int warnings;
} Overview;

static const char *s_titles[] = { "Overview", "Docker", "VMs", "Disks" };
static const char *s_subtitles[] = { "Array, CPU, memory", "Containers", "Virtual machines", "Temperature, health" };

static GFont s_f14, s_f18, s_f18b, s_f24b, s_num;

// Main menu
static Window *s_main_window;
static StatusBarLayer *s_main_status;
static MenuLayer *s_main_menu;

// Overview
static Window *s_overview_window;
static StatusBarLayer *s_overview_status;
static ScrollLayer *s_scroll_layer;
static Layer *s_overview_layer;
static Overview s_ov;
static char s_ov_error[100];
static char s_ov_updated[24];
static bool s_ov_loading;
static AppTimer *s_ov_timer;

// Lists (Docker / VMs / Disks share one window)
static Window *s_list_window;
static StatusBarLayer *s_list_status_bar;
static MenuLayer *s_list_menu;
static Item s_items[MAX_ITEMS];
static int s_item_count;
static int s_items_received;
static int s_list_type = REQ_DOCKER;
static char s_list_msg[100];   // shown when there are no rows (loading, empty, error)
static char s_list_note[24];   // replaces the header summary while busy
static bool s_list_error;
static bool s_action_pending;

// Confirm start/stop
static Window *s_confirm_window;
static Layer *s_confirm_layer;
static int s_confirm_index = -1;

// Outgoing request, kept so it can be retried
static struct {
  int type, action, index, tries;
  bool active;
} s_req;
static AppTimer *s_retry_timer;

// ---------- Drawing helpers ----------

static void draw_text(GContext *ctx, const char *s, GFont f, GRect r, GTextAlignment a, GColor c) {
  graphics_context_set_text_color(ctx, c);
  graphics_draw_text(ctx, s, f, r, GTextOverflowModeTrailingEllipsis, a, NULL);
}

static int text_width(const char *s, GFont f, int max_w) {
  return graphics_text_layout_get_content_size(s, f, GRect(0, 0, max_w, 40),
      GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft).w;
}

#ifdef PBL_COLOR
static GColor led_color(int state) {
  switch (state) {
    case ST_OK:   return GColorMalachite;
    case ST_WARN: return GColorChromeYellow;
    case ST_ERR:  return GColorRed;
    default:      return GColorDarkGray;
  }
}
#endif

// The status LED: a small dot, like a drive-bay light.
// `on_light` is true on a highlighted row (a lighter surface on colour, white on B&W).
static void draw_led(GContext *ctx, GPoint c, int state, bool on_light) {
#ifdef PBL_COLOR
  GColor col = (state == ST_OFF && on_light) ? GColorLightGray : led_color(state);
  graphics_context_set_fill_color(ctx, col);
  graphics_fill_circle(ctx, c, 4);
#else
  GColor ink = on_light ? GColorBlack : GColorWhite;
  graphics_context_set_fill_color(ctx, ink);
  graphics_context_set_stroke_color(ctx, ink);
  if (state == ST_OFF) graphics_draw_circle(ctx, c, 3);
  else graphics_fill_circle(ctx, c, 4);
#endif
}

static void draw_bar(GContext *ctx, GRect r, int pct, GColor fill) {
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  int radius = r.size.h / 2;
  graphics_context_set_fill_color(ctx, C_TRACK);
  graphics_fill_rect(ctx, r, radius, GCornersAll);
#ifndef PBL_COLOR
  graphics_context_set_stroke_color(ctx, GColorWhite);
  graphics_draw_round_rect(ctx, r, radius);
#endif
  int w = r.size.w * pct / 100;
  if (w > 0) {
    if (w < r.size.h) w = r.size.h;
    graphics_context_set_fill_color(ctx, fill);
    graphics_fill_rect(ctx, GRect(r.origin.x, r.origin.y, w, r.size.h), radius, GCornersAll);
  }
}

static GColor level_color(int pct) {
#ifdef PBL_COLOR
  if (pct >= 90) return GColorRed;
#endif
  return C_ACCENT;
}

static void hairline(GContext *ctx, int x, int y, int w) {
  graphics_context_set_stroke_color(ctx, C_LINE);
  graphics_draw_line(ctx, GPoint(x, y), GPoint(x + w - 1, y));
}

static StatusBarLayer *make_status_bar(Layer *root) {
  StatusBarLayer *sb = status_bar_layer_create();
  status_bar_layer_set_colors(sb, C_BG, C_TEXT);
  layer_add_child(root, status_bar_layer_get_layer(sb));
  return sb;
}

static GRect below_status_bar(Layer *root) {
  GRect b = layer_get_bounds(root);
  b.origin.y += STATUS_BAR_LAYER_HEIGHT;
  b.size.h -= STATUS_BAR_LAYER_HEIGHT;
  return b;
}

static bool top_is(Window *w) {
  return window_stack_get_top_window() == w;
}

// ---------- AppMessage ----------

static void list_refresh_ui(void) {
  if (s_list_menu) menu_layer_reload_data(s_list_menu);
}

static void overview_redraw(void) {
  if (s_overview_layer) layer_mark_dirty(s_overview_layer);
}

static void show_request_error(int type, const char *msg) {
  if (type == REQ_OVERVIEW) {
    s_ov_loading = false;
    snprintf(s_ov_error, sizeof(s_ov_error), "%s", msg);
    overview_redraw();
  } else if (type == s_list_type) {
    s_action_pending = false;
    s_list_note[0] = '\0';
    if (s_items_received == 0) {
      s_list_error = true;
      snprintf(s_list_msg, sizeof(s_list_msg), "%s", msg);
    } else {
      snprintf(s_list_note, sizeof(s_list_note), "%s", "Failed");
      vibes_double_pulse();
    }
    list_refresh_ui();
  }
}

static void try_send(void *unused);

static void schedule_retry(const char *give_up_msg) {
  s_req.tries++;
  if (s_req.tries >= MAX_TRIES) {
    s_req.active = false;
    show_request_error(s_req.type, give_up_msg);
    return;
  }
  s_retry_timer = app_timer_register(RETRY_MS, try_send, NULL);
}

static void try_send(void *unused) {
  s_retry_timer = NULL;
  if (!s_req.active) return;
  DictionaryIterator *iter;
  AppMessageResult res = app_message_outbox_begin(&iter);
  if (res != APP_MSG_OK) {
    APP_LOG(APP_LOG_LEVEL_WARNING, "Outbox busy: %d", (int)res);
    schedule_retry("Watch is busy, try again");
    return;
  }
  dict_write_int32(iter, MESSAGE_KEY_REQUEST_TYPE, s_req.type);
  if (s_req.action >= 0) {
    dict_write_int32(iter, MESSAGE_KEY_ACTION, s_req.action);
    dict_write_int32(iter, MESSAGE_KEY_INDEX, s_req.index);
  }
  app_message_outbox_send();
}

static void send_request(int type, int action, int index) {
  if (s_retry_timer) {
    app_timer_cancel(s_retry_timer);
    s_retry_timer = NULL;
  }
  s_req.type = type;
  s_req.action = action;
  s_req.index = index;
  s_req.tries = 0;
  s_req.active = true;
  try_send(NULL);
}

static void outbox_sent(DictionaryIterator *iter, void *context) {
  s_req.active = false;
}

static void outbox_failed(DictionaryIterator *iter, AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_WARNING, "Outbox failed: %d", (int)reason);
  if (s_req.active) schedule_retry("Phone not connected");
}

static void handle_overview(DictionaryIterator *iter) {
  Tuple *t;
  s_ov.loaded = true;
  s_ov_loading = false;
  s_ov_error[0] = '\0';
  s_ov.array_state = (t = dict_find(iter, MESSAGE_KEY_STATE)) ? t->value->int32 : ST_OFF;
  snprintf(s_ov.array_text, sizeof(s_ov.array_text), "%s",
           (t = dict_find(iter, MESSAGE_KEY_ARRAY_STATE)) ? t->value->cstring : "Unknown");
  s_ov.used_pct = (t = dict_find(iter, MESSAGE_KEY_USED_PCT)) ? (int)t->value->int32 : -1;
  snprintf(s_ov.capacity, sizeof(s_ov.capacity), "%s",
           (t = dict_find(iter, MESSAGE_KEY_CAPACITY)) ? t->value->cstring : "");
  s_ov.cpu = (t = dict_find(iter, MESSAGE_KEY_CPU)) ? (int)t->value->int32 : -1;
  s_ov.ram = (t = dict_find(iter, MESSAGE_KEY_RAM)) ? (int)t->value->int32 : -1;
  snprintf(s_ov.uptime, sizeof(s_ov.uptime), "%s",
           (t = dict_find(iter, MESSAGE_KEY_UPTIME)) ? t->value->cstring : "Unknown");
  snprintf(s_ov.parity, sizeof(s_ov.parity), "%s",
           (t = dict_find(iter, MESSAGE_KEY_PARITY)) ? t->value->cstring : "Unknown");
  s_ov.alerts = (t = dict_find(iter, MESSAGE_KEY_ALERTS)) ? (int)t->value->int32 : 0;
  s_ov.warnings = (t = dict_find(iter, MESSAGE_KEY_WARNINGS)) ? (int)t->value->int32 : 0;

  time_t now = time(NULL);
  char clock[12];
  strftime(clock, sizeof(clock), clock_is_24h_style() ? "%H:%M" : "%I:%M %p", localtime(&now));
  snprintf(s_ov_updated, sizeof(s_ov_updated), "Updated %s", clock[0] == '0' && !clock_is_24h_style() ? clock + 1 : clock);
  overview_redraw();
}

static void inbox_received(DictionaryIterator *iter, void *context) {
  Tuple *type_t = dict_find(iter, MESSAGE_KEY_REQUEST_TYPE);
  if (!type_t) return;
  int type = (int)type_t->value->int32;

  Tuple *err_t = dict_find(iter, MESSAGE_KEY_ERROR);
  if (err_t) {
    show_request_error(type, err_t->value->cstring);
    return;
  }

  if (type == REQ_OVERVIEW) {
    handle_overview(iter);
    return;
  }

  // Ignore list data for a list that is no longer on screen.
  if (type != s_list_type) return;

  Tuple *count_t = dict_find(iter, MESSAGE_KEY_COUNT);
  if (count_t) {
    int count = (int)count_t->value->int32;
    if (count > MAX_ITEMS) count = MAX_ITEMS;
    s_item_count = count;
    s_items_received = 0;
    s_list_error = false;
    if (count == 0) {
      static const char *empty[] = { "", "No containers", "No VMs", "No disks" };
      snprintf(s_list_msg, sizeof(s_list_msg), "%s", empty[s_list_type]);
      s_list_note[0] = '\0';
    }
    list_refresh_ui();
    return;
  }

  Tuple *index_t = dict_find(iter, MESSAGE_KEY_INDEX);
  if (index_t) {
    int i = (int)index_t->value->int32;
    if (i < 0 || i >= s_item_count) return;
    Tuple *name_t = dict_find(iter, MESSAGE_KEY_NAME);
    Tuple *status_t = dict_find(iter, MESSAGE_KEY_STATUS);
    Tuple *state_t = dict_find(iter, MESSAGE_KEY_STATE);
    snprintf(s_items[i].name, NAME_LEN, "%s", name_t ? name_t->value->cstring : "?");
    snprintf(s_items[i].status, STATUS_LEN, "%s", status_t ? status_t->value->cstring : "");
    s_items[i].state = state_t ? (uint8_t)state_t->value->int32 : ST_OFF;
    if (i + 1 > s_items_received) s_items_received = i + 1;
    if (s_items_received == s_item_count) {
      s_list_note[0] = '\0';
      if (s_action_pending) {
        s_action_pending = false;
        vibes_short_pulse();
      }
    }
    list_refresh_ui();
  }
}

static void inbox_dropped(AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_WARNING, "Inbox dropped: %d", (int)reason);
}

// ---------- Confirm window ----------

static void confirm_update(Layer *layer, GContext *ctx) {
  GRect b = layer_get_bounds(layer);
  graphics_context_set_fill_color(ctx, C_BG);
  graphics_fill_rect(ctx, b, 0, GCornerNone);
  if (s_confirm_index < 0 || s_confirm_index >= s_items_received) return;

  const Item *it = &s_items[s_confirm_index];
  bool on = it->state != ST_OFF;
  const char *kind = s_list_type == REQ_VMS ? "VM" : "container";
  char label[24];
  snprintf(label, sizeof(label), "%s %s", on ? "Stop" : "Start", kind);

  int x = INSET;
  int w = b.size.w - x - 44;
  int y = b.size.h / 2 - 56;
  draw_text(ctx, label, s_f18, GRect(x, y, w, 24), GTextAlignmentLeft, C_TEXT2);
  graphics_context_set_text_color(ctx, C_TEXT);
  GRect name_r = GRect(x, y + 24, w, 64);
  graphics_draw_text(ctx, it->name, s_f24b, name_r, GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
  int name_h = graphics_text_layout_get_content_size(it->name, s_f24b, name_r,
      GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft).h;
  int sy = y + 24 + name_h + 4;
  draw_led(ctx, GPoint(x + 4, sy + 12), it->state, false);
  draw_text(ctx, it->status, s_f18, GRect(x + 16, sy, w - 16, 24), GTextAlignmentLeft, C_TEXT2);

  draw_text(ctx, "Back to cancel", s_f14, GRect(x, b.size.h - PBL_IF_ROUND_ELSE(44, 28), w, 20),
            GTextAlignmentLeft, C_TEXT2);

  // Select button target: an accent circle with a check, next to the middle button.
  GPoint c = GPoint(b.size.w - PBL_IF_ROUND_ELSE(28, 20), b.size.h / 2);
  graphics_context_set_fill_color(ctx, C_ACCENT);
  graphics_fill_circle(ctx, c, 16);
  graphics_context_set_stroke_color(ctx, GColorBlack);
  graphics_context_set_stroke_width(ctx, 3);
  graphics_draw_line(ctx, GPoint(c.x - 7, c.y), GPoint(c.x - 2, c.y + 5));
  graphics_draw_line(ctx, GPoint(c.x - 2, c.y + 5), GPoint(c.x + 7, c.y - 5));
}

static void confirm_select(ClickRecognizerRef recognizer, void *context) {
  if (s_confirm_index >= 0 && s_confirm_index < s_items_received) {
    int action = s_items[s_confirm_index].state != ST_OFF ? ACT_STOP : ACT_START;
    snprintf(s_list_note, sizeof(s_list_note), "%s", action == ACT_STOP ? "Stopping" : "Starting");
    s_action_pending = true;
    send_request(s_list_type, action, s_confirm_index);
    list_refresh_ui();
  }
  window_stack_pop(true);
}

static void confirm_click_config(void *context) {
  window_single_click_subscribe(BUTTON_ID_SELECT, confirm_select);
}

static void confirm_window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  s_confirm_layer = layer_create(layer_get_bounds(root));
  layer_set_update_proc(s_confirm_layer, confirm_update);
  layer_add_child(root, s_confirm_layer);
}

static void confirm_window_unload(Window *window) {
  layer_destroy(s_confirm_layer);
  s_confirm_layer = NULL;
}

// ---------- List window ----------

static uint16_t list_num_rows(MenuLayer *menu, uint16_t section, void *context) {
  return s_items_received > 0 ? s_items_received : 1;
}

static int16_t list_cell_height(MenuLayer *menu, MenuIndex *idx, void *context) {
  return ROW_H;
}

static int16_t list_header_height(MenuLayer *menu, uint16_t section, void *context) {
  return HEADER_H;
}

static void list_summary(char *buf, size_t len) {
  if (s_list_note[0]) { snprintf(buf, len, "%s", s_list_note); return; }
  if (s_items_received == 0 || s_items_received < s_item_count) { buf[0] = '\0'; return; }
  int on = 0, bad = 0;
  for (int i = 0; i < s_items_received; i++) {
    if (s_items[i].state != ST_OFF) on++;
    if (s_items[i].state >= ST_WARN) bad++;
  }
  if (s_list_type == REQ_DISKS) {
    if (bad) snprintf(buf, len, "%d to check", bad);
    else snprintf(buf, len, "%d disks", s_items_received);
  } else {
    snprintf(buf, len, "%d of %d on", on, s_items_received);
  }
}

static void list_draw_header(GContext *ctx, const Layer *cell, uint16_t section, void *context) {
  GRect b = layer_get_bounds(cell);
  graphics_context_set_fill_color(ctx, C_BG);
  graphics_fill_rect(ctx, b, 0, GCornerNone);
  int x = INSET, w = b.size.w - 2 * INSET;
  char summary[32];
  list_summary(summary, sizeof(summary));
#ifdef PBL_ROUND
  draw_text(ctx, s_titles[s_list_type], s_f18b, GRect(x, -2, w, 24), GTextAlignmentCenter, C_TEXT);
#else
  draw_text(ctx, s_titles[s_list_type], s_f18b, GRect(x, -2, w, 24), GTextAlignmentLeft, C_TEXT);
  draw_text(ctx, summary, s_f18, GRect(x, -2, w, 24), GTextAlignmentRight, C_TEXT2);
#endif
  hairline(ctx, 0, b.size.h - 1, b.size.w);
}

static void list_draw_row(GContext *ctx, const Layer *cell, MenuIndex *idx, void *context) {
  GRect b = layer_get_bounds(cell);
  bool hi = menu_cell_layer_is_highlighted(cell);
  bool light = hi && !PBL_IF_COLOR_ELSE(true, false);  // B&W highlight is white
  GColor fg = light ? GColorBlack : C_TEXT;
  GColor fg2 = light ? GColorBlack : C_TEXT2;
  int x = INSET, w = b.size.w - 2 * INSET;

  if (s_items_received == 0) {
    const char *title = s_item_count > 0 ? "Loading" : s_list_msg;
    draw_text(ctx, title, s_f18b, GRect(x, 2, w, 24), GTextAlignmentLeft, fg);
    if (s_list_error || (s_item_count == 0 && s_list_msg[0] && strcmp(s_list_msg, "Loading") != 0)) {
      draw_text(ctx, "Hold select to refresh", s_f14, GRect(x, 26, w, 20), GTextAlignmentLeft, fg2);
    }
    return;
  }

#ifdef PBL_COLOR
  if (hi) {
    graphics_context_set_fill_color(ctx, C_ACCENT);
    graphics_fill_rect(ctx, GRect(0, 0, 4, b.size.h), 0, GCornerNone);
  }
#endif
  Item *it = &s_items[idx->row];
  int tx = x + 16;
  draw_led(ctx, GPoint(x + 4, 19), it->state, hi);
  draw_text(ctx, it->name, s_f24b, GRect(tx, 0, w - 16, 28), GTextAlignmentLeft, fg);
  draw_text(ctx, it->status, s_f18, GRect(tx, 26, w - 16, 22), GTextAlignmentLeft, fg2);
}

static void list_select(MenuLayer *menu, MenuIndex *idx, void *context) {
  if (s_items_received == 0) return;
  if (s_list_type != REQ_DOCKER && s_list_type != REQ_VMS) return;
  s_confirm_index = idx->row;
  window_stack_push(s_confirm_window, true);
}

static void list_load_request(void) {
  s_item_count = 0;
  s_items_received = 0;
  s_list_error = false;
  s_action_pending = false;
  s_list_note[0] = '\0';
  snprintf(s_list_msg, sizeof(s_list_msg), "Loading");
  list_refresh_ui();
  send_request(s_list_type, -1, 0);
}

static void list_long_select(MenuLayer *menu, MenuIndex *idx, void *context) {
  list_load_request();
}

static void list_window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  window_set_background_color(window, C_BG);
  s_list_status_bar = make_status_bar(root);

  s_list_menu = menu_layer_create(below_status_bar(root));
  menu_layer_set_callbacks(s_list_menu, NULL, (MenuLayerCallbacks) {
    .get_num_rows = list_num_rows,
    .get_cell_height = list_cell_height,
    .get_header_height = list_header_height,
    .draw_header = list_draw_header,
    .draw_row = list_draw_row,
    .select_click = list_select,
    .select_long_click = list_long_select,
  });
  menu_layer_set_normal_colors(s_list_menu, C_BG, C_TEXT);
  menu_layer_set_highlight_colors(s_list_menu, C_HILITE, PBL_IF_COLOR_ELSE(C_TEXT, GColorBlack));
  menu_layer_set_click_config_onto_window(s_list_menu, window);
  layer_add_child(root, menu_layer_get_layer(s_list_menu));

  list_load_request();
}

static void list_window_unload(Window *window) {
  menu_layer_destroy(s_list_menu);
  s_list_menu = NULL;
  status_bar_layer_destroy(s_list_status_bar);
  s_list_status_bar = NULL;
}

// ---------- Overview window ----------

#define OV_HEIGHT 316

static void draw_message(GContext *ctx, GRect b, const char *title, const char *detail, const char *hint) {
  int x = INSET, w = b.size.w - 2 * INSET;
  int y = PBL_IF_ROUND_ELSE(40, 24);
  draw_text(ctx, title, s_f24b, GRect(x, y, w, 30), PBL_IF_ROUND_ELSE(GTextAlignmentCenter, GTextAlignmentLeft), C_TEXT);
  if (detail) {
    draw_text(ctx, detail, s_f18, GRect(x, y + 32, w, 88), PBL_IF_ROUND_ELSE(GTextAlignmentCenter, GTextAlignmentLeft), C_TEXT2);
  }
  if (hint) {
    draw_text(ctx, hint, s_f14, GRect(x, y + 124, w, 20), PBL_IF_ROUND_ELSE(GTextAlignmentCenter, GTextAlignmentLeft), C_TEXT2);
  }
}

static void draw_meter(GContext *ctx, int x, int y, int w, const char *label, int pct) {
  char val[12];
  if (pct >= 0) snprintf(val, sizeof(val), "%d%%", pct);
  else snprintf(val, sizeof(val), "?");
  draw_text(ctx, label, s_f18, GRect(x, y, w, 24), GTextAlignmentLeft, C_TEXT2);
  draw_text(ctx, val, s_f24b, GRect(x, y + 16, w, 30), GTextAlignmentLeft, C_TEXT);
  draw_bar(ctx, GRect(x, y + 48, w, 4), pct, level_color(pct));
}

static void draw_kv(GContext *ctx, int x, int y, int w, const char *k, const char *v, GColor vc) {
  draw_text(ctx, k, s_f18, GRect(x, y, w, 24), GTextAlignmentLeft, C_TEXT2);
  draw_text(ctx, v, s_f18b, GRect(x, y, w, 24), GTextAlignmentRight, vc);
}

static void overview_update(Layer *layer, GContext *ctx) {
  GRect b = layer_get_bounds(layer);
  graphics_context_set_fill_color(ctx, C_BG);
  graphics_fill_rect(ctx, b, 0, GCornerNone);

  if (!s_ov.loaded) {
    if (s_ov_error[0]) draw_message(ctx, b, "Couldn't load", s_ov_error, "Select to retry");
    else draw_message(ctx, b, "Loading", NULL, NULL);
    return;
  }

  int x = INSET, w = b.size.w - 2 * INSET;
  int y = PBL_IF_ROUND_ELSE(16, 4);

  // Array state: label left, LED + state right
  draw_text(ctx, "Array", s_f18, GRect(x, y, w, 24), GTextAlignmentLeft, C_TEXT2);
  int sw = text_width(s_ov.array_text, s_f18b, w);
  draw_text(ctx, s_ov.array_text, s_f18b, GRect(x, y, w, 24), GTextAlignmentRight, C_TEXT);
  draw_led(ctx, GPoint(x + w - sw - 10, y + 12), s_ov.array_state, false);

  // The moment: capacity as a big figure and a bar
  y += 28;
  char num[12];
  if (s_ov.used_pct >= 0) snprintf(num, sizeof(num), "%d", s_ov.used_pct);
  else snprintf(num, sizeof(num), "0");
  int nw = text_width(num, s_num, w);
  draw_text(ctx, num, s_num, GRect(x, y, w, 40), GTextAlignmentLeft, C_TEXT);
  draw_text(ctx, "% used", s_f18, GRect(x + nw + 4, y + 12, w - nw - 4, 24), GTextAlignmentLeft, C_TEXT2);
  y += 44;
  draw_bar(ctx, GRect(x, y, w, 8), s_ov.used_pct, level_color(s_ov.used_pct));
  y += 12;
  draw_text(ctx, s_ov.capacity, s_f18, GRect(x, y, w, 24), GTextAlignmentLeft, C_TEXT2);

  // CPU and memory side by side
  y += 36;
  int cw = (w - 16) / 2;
  draw_meter(ctx, x, y, cw, "CPU", s_ov.cpu);
  draw_meter(ctx, x + cw + 16, y, cw, "Memory", s_ov.ram);

  // Facts
  y += 68;
  char alerts[24];
  if (s_ov.alerts == 0 && s_ov.warnings == 0) snprintf(alerts, sizeof(alerts), "None");
  else if (s_ov.alerts) snprintf(alerts, sizeof(alerts), "%d alert%s", s_ov.alerts, s_ov.alerts == 1 ? "" : "s");
  else snprintf(alerts, sizeof(alerts), "%d warning%s", s_ov.warnings, s_ov.warnings == 1 ? "" : "s");
  GColor alert_c = C_TEXT;
#ifdef PBL_COLOR
  if (s_ov.alerts) alert_c = GColorRed;
  else if (s_ov.warnings) alert_c = GColorChromeYellow;
#endif
  hairline(ctx, x, y, w);
  draw_kv(ctx, x, y + 2, w, "Uptime", s_ov.uptime, C_TEXT);
  hairline(ctx, x, y + 28, w);
  draw_kv(ctx, x, y + 30, w, "Parity", s_ov.parity, C_TEXT);
  hairline(ctx, x, y + 56, w);
  draw_kv(ctx, x, y + 58, w, "Notices", alerts, alert_c);
  hairline(ctx, x, y + 84, w);

  // Footer
  y += 92;
  const char *footer = s_ov_loading ? "Refreshing" : (s_ov_error[0] ? s_ov_error : s_ov_updated);
  draw_text(ctx, footer, s_f14, GRect(x, y, w, 36), PBL_IF_ROUND_ELSE(GTextAlignmentCenter, GTextAlignmentLeft), C_TEXT2);
}

static void overview_request(void) {
  s_ov_loading = true;
  s_ov_error[0] = '\0';
  overview_redraw();
  send_request(REQ_OVERVIEW, -1, 0);
}

static void overview_tick(void *unused) {
  s_ov_timer = app_timer_register(OVERVIEW_REFRESH_MS, overview_tick, NULL);
  if (top_is(s_overview_window)) overview_request();
}

static void overview_refresh(ClickRecognizerRef recognizer, void *context) {
  overview_request();
}

static void overview_click_config(void *context) {
  window_single_click_subscribe(BUTTON_ID_SELECT, overview_refresh);
}

static void overview_window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  window_set_background_color(window, C_BG);
  s_overview_status = make_status_bar(root);
  GRect area = below_status_bar(root);

  s_scroll_layer = scroll_layer_create(area);
  scroll_layer_set_callbacks(s_scroll_layer, (ScrollLayerCallbacks) {
    .click_config_provider = overview_click_config,
  });
  scroll_layer_set_click_config_onto_window(s_scroll_layer, window);
  scroll_layer_set_shadow_hidden(s_scroll_layer, true);

  int h = OV_HEIGHT + PBL_IF_ROUND_ELSE(40, 0);
  s_overview_layer = layer_create(GRect(0, 0, area.size.w, h));
  layer_set_update_proc(s_overview_layer, overview_update);
  scroll_layer_add_child(s_scroll_layer, s_overview_layer);
  scroll_layer_set_content_size(s_scroll_layer, GSize(area.size.w, h));
  layer_add_child(root, scroll_layer_get_layer(s_scroll_layer));

  overview_request();
  s_ov_timer = app_timer_register(OVERVIEW_REFRESH_MS, overview_tick, NULL);
}

static void overview_window_unload(Window *window) {
  if (s_ov_timer) {
    app_timer_cancel(s_ov_timer);
    s_ov_timer = NULL;
  }
  layer_destroy(s_overview_layer);
  s_overview_layer = NULL;
  scroll_layer_destroy(s_scroll_layer);
  s_scroll_layer = NULL;
  status_bar_layer_destroy(s_overview_status);
  s_overview_status = NULL;
}

// ---------- Main menu ----------

static uint16_t main_num_rows(MenuLayer *menu, uint16_t section, void *context) {
  return 4;
}

static int16_t main_cell_height(MenuLayer *menu, MenuIndex *idx, void *context) {
  return ROW_H;
}

static void main_draw_row(GContext *ctx, const Layer *cell, MenuIndex *idx, void *context) {
  GRect b = layer_get_bounds(cell);
  bool hi = menu_cell_layer_is_highlighted(cell);
  bool light = hi && !PBL_IF_COLOR_ELSE(true, false);
  int x = INSET, w = b.size.w - 2 * INSET;
#ifdef PBL_COLOR
  if (hi) {
    graphics_context_set_fill_color(ctx, C_ACCENT);
    graphics_fill_rect(ctx, GRect(0, 0, 4, b.size.h), 0, GCornerNone);
  }
#endif
  GTextAlignment a = PBL_IF_ROUND_ELSE(GTextAlignmentCenter, GTextAlignmentLeft);
  draw_text(ctx, s_titles[idx->row], s_f24b, GRect(x, 0, w, 28), a, light ? GColorBlack : C_TEXT);
  draw_text(ctx, s_subtitles[idx->row], s_f18, GRect(x, 26, w, 22), a, light ? GColorBlack : C_TEXT2);
}

static void main_select(MenuLayer *menu, MenuIndex *idx, void *context) {
  if (idx->row == REQ_OVERVIEW) {
    window_stack_push(s_overview_window, true);
  } else {
    s_list_type = idx->row;
    window_stack_push(s_list_window, true);
  }
}

static void main_window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  window_set_background_color(window, C_BG);
  s_main_status = make_status_bar(root);
  s_main_menu = menu_layer_create(below_status_bar(root));
  menu_layer_set_callbacks(s_main_menu, NULL, (MenuLayerCallbacks) {
    .get_num_rows = main_num_rows,
    .get_cell_height = main_cell_height,
    .draw_row = main_draw_row,
    .select_click = main_select,
  });
  menu_layer_set_normal_colors(s_main_menu, C_BG, C_TEXT);
  menu_layer_set_highlight_colors(s_main_menu, C_HILITE, PBL_IF_COLOR_ELSE(C_TEXT, GColorBlack));
  menu_layer_set_click_config_onto_window(s_main_menu, window);
  layer_add_child(root, menu_layer_get_layer(s_main_menu));
}

static void main_window_unload(Window *window) {
  menu_layer_destroy(s_main_menu);
  s_main_menu = NULL;
  status_bar_layer_destroy(s_main_status);
  s_main_status = NULL;
}

// ---------- App lifecycle ----------

static Window *make_window(WindowHandler load, WindowHandler unload) {
  Window *w = window_create();
  window_set_background_color(w, C_BG);
  window_set_window_handlers(w, (WindowHandlers) { .load = load, .unload = unload });
  return w;
}

static void init(void) {
  s_f14 = fonts_get_system_font(FONT_KEY_GOTHIC_14);
  s_f18 = fonts_get_system_font(FONT_KEY_GOTHIC_18);
  s_f18b = fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD);
  s_f24b = fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD);
  s_num = fonts_get_system_font(FONT_KEY_LECO_32_BOLD_NUMBERS);

  app_message_register_inbox_received(inbox_received);
  app_message_register_inbox_dropped(inbox_dropped);
  app_message_register_outbox_sent(outbox_sent);
  app_message_register_outbox_failed(outbox_failed);
  app_message_open(1024, 128);

  s_main_window = make_window(main_window_load, main_window_unload);
  s_overview_window = make_window(overview_window_load, overview_window_unload);
  s_list_window = make_window(list_window_load, list_window_unload);
  s_confirm_window = make_window(confirm_window_load, confirm_window_unload);
  window_set_click_config_provider(s_confirm_window, confirm_click_config);

  window_stack_push(s_main_window, true);
}

static void deinit(void) {
  window_destroy(s_confirm_window);
  window_destroy(s_list_window);
  window_destroy(s_overview_window);
  window_destroy(s_main_window);
}

int main(void) {
  init();
  app_event_loop();
  deinit();
}
