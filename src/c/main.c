// Unraid for Pebble - watch side
// Main menu -> Overview / Docker / VMs / Disks
// In Docker and VMs: SELECT on a row to start/stop it. Long-press SELECT to refresh a list.

#include <pebble.h>

#define MAX_ITEMS 32
#define NAME_LEN 28
#define STATUS_LEN 24

enum { REQ_OVERVIEW = 0, REQ_DOCKER = 1, REQ_VMS = 2, REQ_DISKS = 3 };
enum { ACT_STOP = 0, ACT_START = 1 };

typedef struct {
  char name[NAME_LEN];
  char status[STATUS_LEN];
  bool running;
} Item;

static const char *s_titles[] = { "Overview", "Docker", "VMs", "Disks" };
static const char *s_subtitles[] = { "Array, CPU, RAM", "Containers", "Virtual machines", "Temps & health" };

// Main menu
static Window *s_main_window;
static MenuLayer *s_main_menu;

// Overview
static Window *s_overview_window;
static ScrollLayer *s_scroll_layer;
static TextLayer *s_overview_text;
static char s_overview_buf[512] = "Loading...";

// Lists (Docker / VMs / Disks share one window)
static Window *s_list_window;
static MenuLayer *s_list_menu;
static Item s_items[MAX_ITEMS];
static int s_item_count = 0;
static int s_items_received = 0;
static int s_list_type = REQ_DOCKER;
static char s_list_status[64] = "Loading...";

// Confirm start/stop
static Window *s_confirm_window;
static TextLayer *s_confirm_text;
static char s_confirm_buf[128];
static int s_confirm_index = -1;

// ---------- AppMessage ----------

static void send_request(int type, int action, int index) {
  DictionaryIterator *iter;
  AppMessageResult res = app_message_outbox_begin(&iter);
  if (res != APP_MSG_OK) {
    APP_LOG(APP_LOG_LEVEL_WARNING, "Outbox busy: %d", (int)res);
    if (type == REQ_OVERVIEW) {
      snprintf(s_overview_buf, sizeof(s_overview_buf), "Busy, press SELECT to retry");
    } else {
      snprintf(s_list_status, sizeof(s_list_status), "Busy, hold SELECT to retry");
    }
    return;
  }
  dict_write_int32(iter, MESSAGE_KEY_REQUEST_TYPE, type);
  if (action >= 0) {
    dict_write_int32(iter, MESSAGE_KEY_ACTION, action);
    dict_write_int32(iter, MESSAGE_KEY_INDEX, index);
  }
  app_message_outbox_send();
}

static void overview_layout(void) {
  if (!s_overview_text || !s_scroll_layer) return;
  Layer *text_layer = text_layer_get_layer(s_overview_text);
  GRect frame = layer_get_frame(text_layer);
  // Measure with a tall frame, then shrink to fit the content.
  frame.size.h = 2000;
  layer_set_frame(text_layer, frame);
  text_layer_set_text(s_overview_text, s_overview_buf);
  GSize content = text_layer_get_content_size(s_overview_text);
  frame.size.h = content.h + 8;
  layer_set_frame(text_layer, frame);
  GRect bounds = layer_get_bounds(window_get_root_layer(s_overview_window));
  scroll_layer_set_content_size(s_scroll_layer,
      GSize(bounds.size.w, frame.origin.y + frame.size.h + PBL_IF_ROUND_ELSE(40, 4)));
}

static void list_refresh_ui(void) {
  if (s_list_menu) {
    menu_layer_reload_data(s_list_menu);
  }
}

static void inbox_received(DictionaryIterator *iter, void *context) {
  Tuple *type_t = dict_find(iter, MESSAGE_KEY_REQUEST_TYPE);
  if (!type_t) return;
  int type = (int)type_t->value->int32;

  Tuple *err_t = dict_find(iter, MESSAGE_KEY_ERROR);
  if (err_t) {
    if (type == REQ_OVERVIEW) {
      snprintf(s_overview_buf, sizeof(s_overview_buf), "Error:\n%s\n\nSELECT to retry", err_t->value->cstring);
      overview_layout();
    } else if (type == s_list_type) {
      snprintf(s_list_status, sizeof(s_list_status), "%s", err_t->value->cstring);
      s_item_count = 0;
      s_items_received = 0;
      list_refresh_ui();
    }
    return;
  }

  Tuple *ov_t = dict_find(iter, MESSAGE_KEY_OVERVIEW_TEXT);
  if (ov_t && type == REQ_OVERVIEW) {
    snprintf(s_overview_buf, sizeof(s_overview_buf), "%s", ov_t->value->cstring);
    overview_layout();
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
    snprintf(s_list_status, sizeof(s_list_status), "%s", count == 0 ? "Nothing found" : "Loading...");
    list_refresh_ui();
    return;
  }

  Tuple *index_t = dict_find(iter, MESSAGE_KEY_INDEX);
  if (index_t) {
    int i = (int)index_t->value->int32;
    if (i < 0 || i >= s_item_count) return;
    Tuple *name_t = dict_find(iter, MESSAGE_KEY_NAME);
    Tuple *status_t = dict_find(iter, MESSAGE_KEY_STATUS);
    Tuple *running_t = dict_find(iter, MESSAGE_KEY_RUNNING);
    snprintf(s_items[i].name, NAME_LEN, "%s", name_t ? name_t->value->cstring : "?");
    snprintf(s_items[i].status, STATUS_LEN, "%s", status_t ? status_t->value->cstring : "");
    s_items[i].running = running_t ? (running_t->value->int32 != 0) : false;
    if (i + 1 > s_items_received) s_items_received = i + 1;
    if (s_items_received == s_item_count) {
      snprintf(s_list_status, sizeof(s_list_status), "%d items", s_item_count);
    }
    list_refresh_ui();
  }
}

static void inbox_dropped(AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_WARNING, "Inbox dropped: %d", (int)reason);
}

static void outbox_failed(DictionaryIterator *iter, AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_WARNING, "Outbox failed: %d", (int)reason);
  snprintf(s_overview_buf, sizeof(s_overview_buf), "Phone not reachable.\n\nSELECT to retry");
  overview_layout();
  snprintf(s_list_status, sizeof(s_list_status), "Phone not reachable");
  list_refresh_ui();
}

// ---------- Confirm window ----------

static void confirm_select(ClickRecognizerRef recognizer, void *context) {
  if (s_confirm_index >= 0 && s_confirm_index < s_items_received) {
    int action = s_items[s_confirm_index].running ? ACT_STOP : ACT_START;
    snprintf(s_list_status, sizeof(s_list_status), "Working...");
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
  GRect bounds = layer_get_bounds(root);
  int inset = PBL_IF_ROUND_ELSE(20, 6);
  s_confirm_text = text_layer_create(GRect(inset, PBL_IF_ROUND_ELSE(40, 20),
                                           bounds.size.w - 2 * inset, bounds.size.h - 40));
  text_layer_set_font(s_confirm_text, fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD));
  text_layer_set_text_alignment(s_confirm_text, GTextAlignmentCenter);
  text_layer_set_background_color(s_confirm_text, GColorClear);

  const Item *it = &s_items[s_confirm_index];
  snprintf(s_confirm_buf, sizeof(s_confirm_buf), "%s\n%s?\n\nSELECT = yes\nBACK = no",
           it->running ? "Stop" : "Start", it->name);
  text_layer_set_text(s_confirm_text, s_confirm_buf);
  layer_add_child(root, text_layer_get_layer(s_confirm_text));
}

static void confirm_window_unload(Window *window) {
  text_layer_destroy(s_confirm_text);
  s_confirm_text = NULL;
}

// ---------- List window ----------

static uint16_t list_num_rows(MenuLayer *menu, uint16_t section, void *context) {
  return s_items_received > 0 ? s_items_received : 1;
}

static int16_t list_header_height(MenuLayer *menu, uint16_t section, void *context) {
  return PBL_IF_RECT_ELSE(MENU_CELL_BASIC_HEADER_HEIGHT, 0);
}

static void list_draw_header(GContext *ctx, const Layer *cell, uint16_t section, void *context) {
  static char header[80];
  snprintf(header, sizeof(header), "%s - %s", s_titles[s_list_type], s_list_status);
  menu_cell_basic_header_draw(ctx, cell, header);
}

static void list_draw_row(GContext *ctx, const Layer *cell, MenuIndex *idx, void *context) {
  if (s_items_received == 0) {
    menu_cell_basic_draw(ctx, cell, s_titles[s_list_type], s_list_status, NULL);
    return;
  }
  Item *it = &s_items[idx->row];
  menu_cell_basic_draw(ctx, cell, it->name, it->status, NULL);
}

static void list_select(MenuLayer *menu, MenuIndex *idx, void *context) {
  if (s_items_received == 0) return;
  if (s_list_type != REQ_DOCKER && s_list_type != REQ_VMS) return;
  s_confirm_index = idx->row;
  window_stack_push(s_confirm_window, true);
}

static void list_long_select(MenuLayer *menu, MenuIndex *idx, void *context) {
  s_item_count = 0;
  s_items_received = 0;
  snprintf(s_list_status, sizeof(s_list_status), "Loading...");
  list_refresh_ui();
  send_request(s_list_type, -1, 0);
}

static void list_window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  GRect bounds = layer_get_bounds(root);

  s_item_count = 0;
  s_items_received = 0;
  snprintf(s_list_status, sizeof(s_list_status), "Loading...");

  s_list_menu = menu_layer_create(bounds);
  menu_layer_set_callbacks(s_list_menu, NULL, (MenuLayerCallbacks) {
    .get_num_rows = list_num_rows,
    .get_header_height = list_header_height,
    .draw_header = list_draw_header,
    .draw_row = list_draw_row,
    .select_click = list_select,
    .select_long_click = list_long_select,
  });
  menu_layer_set_highlight_colors(s_list_menu, PBL_IF_COLOR_ELSE(GColorOrange, GColorBlack), GColorWhite);
  menu_layer_set_click_config_onto_window(s_list_menu, window);
  layer_add_child(root, menu_layer_get_layer(s_list_menu));

  send_request(s_list_type, -1, 0);
}

static void list_window_unload(Window *window) {
  menu_layer_destroy(s_list_menu);
  s_list_menu = NULL;
}

// ---------- Overview window ----------

static void overview_refresh(ClickRecognizerRef recognizer, void *context) {
  snprintf(s_overview_buf, sizeof(s_overview_buf), "Loading...");
  overview_layout();
  send_request(REQ_OVERVIEW, -1, 0);
}

static void overview_click_config(void *context) {
  window_single_click_subscribe(BUTTON_ID_SELECT, overview_refresh);
}

static void overview_window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  GRect bounds = layer_get_bounds(root);

  s_scroll_layer = scroll_layer_create(bounds);
  scroll_layer_set_callbacks(s_scroll_layer, (ScrollLayerCallbacks) {
    .click_config_provider = overview_click_config,
  });
  scroll_layer_set_click_config_onto_window(s_scroll_layer, window);
  scroll_layer_set_shadow_hidden(s_scroll_layer, true);

  int inset = PBL_IF_ROUND_ELSE(22, 4);
  s_overview_text = text_layer_create(GRect(inset, PBL_IF_ROUND_ELSE(24, 2),
                                            bounds.size.w - 2 * inset, 2000));
  text_layer_set_font(s_overview_text, fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD));
  text_layer_set_text_alignment(s_overview_text, PBL_IF_ROUND_ELSE(GTextAlignmentCenter, GTextAlignmentLeft));
  text_layer_set_background_color(s_overview_text, GColorClear);
  scroll_layer_add_child(s_scroll_layer, text_layer_get_layer(s_overview_text));
  layer_add_child(root, scroll_layer_get_layer(s_scroll_layer));

  snprintf(s_overview_buf, sizeof(s_overview_buf), "Loading...");
  overview_layout();
  send_request(REQ_OVERVIEW, -1, 0);
}

static void overview_window_unload(Window *window) {
  text_layer_destroy(s_overview_text);
  s_overview_text = NULL;
  scroll_layer_destroy(s_scroll_layer);
  s_scroll_layer = NULL;
}

// ---------- Main menu ----------

static uint16_t main_num_rows(MenuLayer *menu, uint16_t section, void *context) {
  return 4;
}

static void main_draw_row(GContext *ctx, const Layer *cell, MenuIndex *idx, void *context) {
  menu_cell_basic_draw(ctx, cell, s_titles[idx->row], s_subtitles[idx->row], NULL);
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
  s_main_menu = menu_layer_create(layer_get_bounds(root));
  menu_layer_set_callbacks(s_main_menu, NULL, (MenuLayerCallbacks) {
    .get_num_rows = main_num_rows,
    .draw_row = main_draw_row,
    .select_click = main_select,
  });
  menu_layer_set_highlight_colors(s_main_menu, PBL_IF_COLOR_ELSE(GColorOrange, GColorBlack), GColorWhite);
  menu_layer_set_click_config_onto_window(s_main_menu, window);
  layer_add_child(root, menu_layer_get_layer(s_main_menu));
}

static void main_window_unload(Window *window) {
  menu_layer_destroy(s_main_menu);
  s_main_menu = NULL;
}

// ---------- App lifecycle ----------

static void init(void) {
  app_message_register_inbox_received(inbox_received);
  app_message_register_inbox_dropped(inbox_dropped);
  app_message_register_outbox_failed(outbox_failed);
  app_message_open(1024, 128);

  s_main_window = window_create();
  window_set_window_handlers(s_main_window, (WindowHandlers) {
    .load = main_window_load,
    .unload = main_window_unload,
  });

  s_overview_window = window_create();
  window_set_window_handlers(s_overview_window, (WindowHandlers) {
    .load = overview_window_load,
    .unload = overview_window_unload,
  });

  s_list_window = window_create();
  window_set_window_handlers(s_list_window, (WindowHandlers) {
    .load = list_window_load,
    .unload = list_window_unload,
  });

  s_confirm_window = window_create();
  window_set_click_config_provider(s_confirm_window, confirm_click_config);
  window_set_window_handlers(s_confirm_window, (WindowHandlers) {
    .load = confirm_window_load,
    .unload = confirm_window_unload,
  });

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