#include "watch_ui.h"
#include "evo_time_font.h"
#include "firmware_version.h"
#include "HWCDC.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include <cstdio>
#include <cstring>

extern HWCDC USBSerial;

namespace {
constexpr int kWidth = 410;
constexpr int kHeight = 502;
constexpr uint32_t kBackground = 0x000000;
constexpr uint32_t kPanel = 0x0B0B0B;
constexpr uint32_t kPanelPressed = 0x202020;
constexpr uint32_t kText = 0xF4F7FB;
constexpr uint32_t kMuted = 0x7F8B9E;
constexpr uint32_t kAccent = 0x3DE1D3;
constexpr uint32_t kAccentBlue = 0x55A7FF;
const char *kWeekdays[] = {"DOMINGO", "LUNES", "MARTES", "MIERCOLES", "JUEVES", "VIERNES", "SABADO"};
const char *kMonths[] = {"", "ENERO", "FEBRERO", "MARZO", "ABRIL", "MAYO", "JUNIO", "JULIO", "AGOSTO", "SEPTIEMBRE", "OCTUBRE", "NOVIEMBRE", "DICIEMBRE"};
uint8_t indexOf(WatchUi::Page page) { return static_cast<uint8_t>(page); }
const char *trendText(ServerTrend trend) {
  switch (trend) {
    case ServerTrend::Up: return "^";
    case ServerTrend::Down: return "v";
    case ServerTrend::Stable: return "=";
    default: return "";
  }
}
uint32_t pcStateColor(PcState state) {
  switch (state) {
    case PcState::NoWifi:
    case PcState::Stale: return 0xFFB454;
    case PcState::Connecting: return kAccentBlue;
    case PcState::Online: return kAccent;
    case PcState::Offline: return 0xFF8797;
    case PcState::Error: return 0xFF5D73;
    default: return kMuted;
  }
}
}

lv_obj_t *WatchUi::createPage(lv_obj_t *root, uint32_t color) {
  lv_obj_t *page = lv_obj_create(root);
  lv_obj_set_size(page, kWidth, kHeight);
  lv_obj_set_pos(page, 0, 0);
  lv_obj_set_style_bg_color(page, lv_color_hex(color), 0);
  lv_obj_set_style_border_width(page, 0, 0);
  lv_obj_set_style_radius(page, 0, 0);
  lv_obj_set_style_pad_all(page, 0, 0);
  lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(page, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(page, LV_OBJ_FLAG_GESTURE_BUBBLE);
  return page;
}

lv_obj_t *WatchUi::createLabel(lv_obj_t *parent, const lv_font_t *font, uint32_t color, int width) {
  lv_obj_t *label = lv_label_create(parent);
  lv_obj_set_width(label, width);
  lv_obj_set_style_text_font(label, font, 0);
  lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_add_flag(label, LV_OBJ_FLAG_GESTURE_BUBBLE);
  return label;
}

lv_obj_t *WatchUi::createButton(lv_obj_t *parent, const char *text, const char *description,
                                Page destination) {
  lv_obj_t *button = lv_button_create(parent);
  lv_obj_set_size(button, 350, 82);
  lv_obj_set_flex_grow(button, 0);
  lv_obj_set_style_radius(button, 24, 0);
  lv_obj_set_style_bg_color(button, lv_color_hex(0x07090C), 0);
  lv_obj_set_style_bg_color(button, lv_color_hex(0x141A20), LV_STATE_PRESSED);
  lv_obj_set_style_pad_all(button, 0, 0);
  lv_obj_set_style_shadow_width(button, 0, 0);
  lv_obj_clear_flag(button, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *indicator = lv_obj_create(button);
  lv_obj_set_size(indicator, 4, 30);
  lv_obj_align(indicator, LV_ALIGN_LEFT_MID, 16, 0);
  lv_obj_set_style_bg_color(indicator, lv_color_hex(kAccent), 0);
  lv_obj_set_style_border_width(indicator, 0, 0);
  lv_obj_set_style_radius(indicator, LV_RADIUS_CIRCLE, 0);
  lv_obj_clear_flag(indicator, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(indicator, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t *label = createLabel(button, &lv_font_montserrat_18, kText, 280);
  lv_label_set_text(label, text);
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_align(label, LV_ALIGN_LEFT_MID, 36, -12);
  lv_obj_t *detail = createLabel(button, &lv_font_montserrat_14, kMuted, 280);
  lv_label_set_text(detail, description);
  lv_obj_set_style_text_align(detail, LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_align(detail, LV_ALIGN_LEFT_MID, 36, 15);
  for (size_t i = 0; i < kMenuItemCount; ++i) {
    if (menuDestinations[i] == destination && !menuButtons[i]) {
      menuButtons[i] = button;
      menuDetailLabels[i] = detail;
      break;
    }
  }
  lv_obj_add_event_cb(button, buttonEvent, LV_EVENT_CLICKED, this);
  return button;
}

lv_obj_t *WatchUi::createBackButton(lv_obj_t *parent) {
  lv_obj_t *button = lv_button_create(parent);
  lv_obj_set_size(button, 150, 60);
  lv_obj_align(button, LV_ALIGN_TOP_LEFT, 20, 18);
  lv_obj_set_style_radius(button, 20, 0);
  lv_obj_set_style_bg_color(button, lv_color_hex(kPanel), 0);
  lv_obj_set_style_bg_color(button, lv_color_hex(kPanelPressed), LV_STATE_PRESSED);
  lv_obj_add_flag(button, LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_t *label = createLabel(button, &lv_font_montserrat_16, kText, 126);
  lv_label_set_text(label, "< VOLVER");
  lv_obj_center(label);
  lv_obj_add_event_cb(button, buttonEvent, LV_EVENT_CLICKED, this);
  return button;
}

void WatchUi::createClockPage(lv_obj_t *root) {
  lv_obj_t *page = createPage(root, kBackground);
  pages[indexOf(Page::Clock)] = page;

  // Cabecera ligera: negro AMOLED real, sin una tarjeta opaca permanente.
  lv_obj_t *status = lv_obj_create(page);
  lv_obj_set_size(status, 366, 48);
  lv_obj_align(status, LV_ALIGN_TOP_MID, 0, 20);
  lv_obj_set_style_bg_opa(status, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(status, 0, 0);
  lv_obj_set_style_pad_all(status, 0, 0);
  lv_obj_clear_flag(status, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(status, LV_OBJ_FLAG_GESTURE_BUBBLE);
  brandLabel = createLabel(status, &lv_font_montserrat_14, kAccent, 100);
  lv_obj_set_style_text_letter_space(brandLabel, 2, 0);
  lv_label_set_text(brandLabel, "EVO WATCH");
  lv_obj_align(brandLabel, LV_ALIGN_LEFT_MID, 0, 0);
  radioSummary = createLabel(status, &lv_font_montserrat_14, kMuted, 112);
  lv_label_set_text(radioSummary, "BT -   WIFI -");
  lv_obj_align(radioSummary, LV_ALIGN_CENTER, 2, 0);
  batteryLabel = createLabel(status, &lv_font_montserrat_14, kText, 58);
  lv_label_set_text(batteryLabel, "--%");
  lv_obj_align(batteryLabel, LV_ALIGN_RIGHT_MID, -42, 0);
  lv_obj_t *batteryBody = lv_obj_create(status);
  lv_obj_set_size(batteryBody, 34, 16);
  lv_obj_align(batteryBody, LV_ALIGN_RIGHT_MID, -2, 0);
  lv_obj_set_style_bg_opa(batteryBody, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(batteryBody, 2, 0);
  lv_obj_set_style_border_color(batteryBody, lv_color_hex(0x647184), 0);
  lv_obj_set_style_radius(batteryBody, 4, 0);
  lv_obj_set_style_pad_all(batteryBody, 2, 0);
  lv_obj_clear_flag(batteryBody, LV_OBJ_FLAG_SCROLLABLE);
  batteryFill = lv_obj_create(batteryBody);
  lv_obj_set_size(batteryFill, 2, 8);
  lv_obj_align(batteryFill, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_set_style_bg_color(batteryFill, lv_color_hex(kAccent), 0);
  lv_obj_set_style_border_width(batteryFill, 0, 0);
  lv_obj_set_style_radius(batteryFill, 2, 0);
  lv_obj_clear_flag(batteryFill, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *headerLine = lv_obj_create(page);
  lv_obj_set_size(headerLine, 366, 1);
  lv_obj_align(headerLine, LV_ALIGN_TOP_MID, 0, 74);
  lv_obj_set_style_bg_color(headerLine, lv_color_hex(0x18202A), 0);
  lv_obj_set_style_border_width(headerLine, 0, 0);

  timeFrame = lv_obj_create(page);
  lv_obj_set_size(timeFrame, 374, 126);
  lv_obj_align(timeFrame, LV_ALIGN_TOP_MID, 0, 104);
  lv_obj_set_style_bg_color(timeFrame, lv_color_hex(0x050708), 0);
  lv_obj_set_style_bg_opa(timeFrame, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(timeFrame, 1, 0);
  lv_obj_set_style_border_color(timeFrame, lv_color_hex(0x152029), 0);
  lv_obj_set_style_radius(timeFrame, 36, 0);
  lv_obj_set_style_pad_all(timeFrame, 0, 0);
  lv_obj_clear_flag(timeFrame, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(timeFrame, LV_OBJ_FLAG_GESTURE_BUBBLE);

  timeLabel = createLabel(page, &lv_font_montserrat_48, kText, 360);
  lv_obj_set_style_text_letter_space(timeLabel, 1, 0);
  lv_label_set_text(timeLabel, "--:--");
  lv_obj_align(timeLabel, LV_ALIGN_TOP_MID, 0, 92);
  largeTimeLabel = createLabel(page, &evo_time_76, kText, 390);
  lv_obj_set_size(largeTimeLabel, 390, 86);
  lv_label_set_long_mode(largeTimeLabel, LV_LABEL_LONG_CLIP);
  lv_obj_set_style_text_align(largeTimeLabel, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_letter_space(largeTimeLabel, 1, 0);
  lv_label_set_text(largeTimeLabel, "--:--");
  lv_obj_align(largeTimeLabel, LV_ALIGN_TOP_MID, 0, 124);
  secondsLabel = createLabel(page, &lv_font_montserrat_20, kAccent, 52);
  lv_label_set_text(secondsLabel, "--");
  lv_obj_align(secondsLabel, LV_ALIGN_TOP_RIGHT, -28, 198);

  weekdayLabel = createLabel(page, &lv_font_montserrat_20, kText, 350);
  lv_obj_set_style_text_letter_space(weekdayLabel, 3, 0);
  lv_label_set_text(weekdayLabel, "RTC NO DISPONIBLE");
  lv_obj_align(weekdayLabel, LV_ALIGN_TOP_MID, 0, 254);

  dateCard = lv_obj_create(page);
  lv_obj_set_size(dateCard, 334, 64);
  lv_obj_align(dateCard, LV_ALIGN_TOP_MID, 0, 294);
  lv_obj_set_style_bg_color(dateCard, lv_color_hex(0x080A0D), 0);
  lv_obj_set_style_border_width(dateCard, 1, 0);
  lv_obj_set_style_border_color(dateCard, lv_color_hex(0x1A222C), 0);
  lv_obj_set_style_radius(dateCard, 22, 0);
  lv_obj_set_style_pad_all(dateCard, 0, 0);
  lv_obj_clear_flag(dateCard, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(dateCard, LV_OBJ_FLAG_GESTURE_BUBBLE);
  dateCaption = createLabel(dateCard, &lv_font_montserrat_14, kMuted, 90);
  lv_label_set_text(dateCaption, "HOY");
  lv_obj_align(dateCaption, LV_ALIGN_LEFT_MID, 18, 0);
  dateLabel = createLabel(dateCard, &lv_font_montserrat_18, kText, 220);
  lv_label_set_text(dateLabel, "-- ----");
  lv_obj_set_style_text_align(dateLabel, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_align(dateLabel, LV_ALIGN_RIGHT_MID, -18, 0);

  accentLine = lv_obj_create(page);
  lv_obj_set_size(accentLine, 54, 3);
  lv_obj_set_style_radius(accentLine, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_width(accentLine, 0, 0);
  lv_obj_set_style_bg_color(accentLine, lv_color_hex(kAccent), 0);
  lv_obj_align(accentLine, LV_ALIGN_TOP_MID, 0, 388);
  serverFaceStateLabel = createLabel(page, &lv_font_montserrat_16, kAccent, 350);
  lv_label_set_text(serverFaceStateLabel, "SERVER  --");
  lv_obj_align(serverFaceStateLabel, LV_ALIGN_TOP_MID, 0, 166);
  lv_obj_add_flag(serverFaceStateLabel, LV_OBJ_FLAG_HIDDEN);
  const char *metricNames[] = {"CPU", "TEMP", "RAM", "DISCO"};
  for (uint8_t i = 0; i < 4; ++i) {
    serverFaceCards[i] = lv_obj_create(page);
    lv_obj_set_size(serverFaceCards[i], 164, 78);
    lv_obj_set_pos(serverFaceCards[i], 35 + (i % 2) * 176, 202 + (i / 2) * 90);
    lv_obj_set_style_bg_color(serverFaceCards[i], lv_color_hex(0x080B0E), 0);
    lv_obj_set_style_border_width(serverFaceCards[i], 3, 0);
    lv_obj_set_style_border_side(serverFaceCards[i], LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_style_border_color(serverFaceCards[i],
                                  lv_color_hex(i == 0 ? 0x55A7FF : i == 1 ? 0xFFB454 :
                                               i == 2 ? kAccent : 0xA88BFF), 0);
    lv_obj_set_style_radius(serverFaceCards[i], 22, 0);
    lv_obj_set_style_pad_all(serverFaceCards[i], 0, 0);
    lv_obj_clear_flag(serverFaceCards[i], LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(serverFaceCards[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *caption = createLabel(serverFaceCards[i], &lv_font_montserrat_14, kMuted, 120);
    lv_label_set_text(caption, metricNames[i]);
    lv_obj_align(caption, LV_ALIGN_TOP_LEFT, 15, 10);
    lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_LEFT, 0);
    serverFaceValueLabels[i] = createLabel(serverFaceCards[i], &lv_font_montserrat_24, kText, 140);
    lv_label_set_text(serverFaceValueLabels[i], "--");
    lv_obj_align(serverFaceValueLabels[i], LV_ALIGN_BOTTOM_LEFT, 15, -9);
    lv_obj_set_style_text_align(serverFaceValueLabels[i], LV_TEXT_ALIGN_LEFT, 0);
  }
  menuHotspot = lv_obj_create(page);
  lv_obj_set_size(menuHotspot, 140, 44);
  lv_obj_align(menuHotspot, LV_ALIGN_BOTTOM_MID, 0, -2);
  lv_obj_set_style_bg_opa(menuHotspot, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(menuHotspot, 0, 0);
  lv_obj_set_style_pad_all(menuHotspot, 0, 0);
  lv_obj_clear_flag(menuHotspot, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(menuHotspot, LV_OBJ_FLAG_CLICKABLE);
  menuIndicator = lv_obj_create(menuHotspot);
  lv_obj_set_size(menuIndicator, 38, 4);
  lv_obj_align(menuIndicator, LV_ALIGN_BOTTOM_MID, 0, -9);
  lv_obj_set_style_bg_color(menuIndicator, lv_color_hex(0x425064), 0);
  lv_obj_set_style_border_width(menuIndicator, 0, 0);
  lv_obj_set_style_radius(menuIndicator, LV_RADIUS_CIRCLE, 0);
  lv_obj_clear_flag(menuIndicator, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(menuIndicator, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(menuHotspot, buttonEvent, LV_EVENT_CLICKED, this);
}

void WatchUi::createMenuPage(lv_obj_t *root) {
  lv_obj_t *page = createPage(root, kBackground);
  pages[indexOf(Page::Menu)] = page;
  menuBackButton = createBackButton(page);
  lv_label_set_text(lv_obj_get_child(menuBackButton, 0), "< RELOJ");
  lv_obj_t *title = createLabel(page, &lv_font_montserrat_24, kText, 210);
  lv_label_set_text(title, "EVO CONTROL");
  lv_obj_align(title, LV_ALIGN_TOP_RIGHT, -20, 35);

  menuList = lv_obj_create(page);
  lv_obj_set_size(menuList, 390, 410);
  lv_obj_align(menuList, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_set_style_bg_opa(menuList, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(menuList, 0, 0);
  lv_obj_set_style_radius(menuList, 0, 0);
  lv_obj_set_style_pad_top(menuList, 12, 0);
  lv_obj_set_style_pad_bottom(menuList, 24, 0);
  lv_obj_set_style_pad_left(menuList, 10, 0);
  lv_obj_set_style_pad_right(menuList, 10, 0);
  lv_obj_set_style_pad_row(menuList, 12, 0);
  lv_obj_set_flex_flow(menuList, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(menuList, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_scroll_dir(menuList, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(menuList, LV_SCROLLBAR_MODE_ACTIVE);
  lv_obj_set_scroll_snap_y(menuList, LV_SCROLL_SNAP_NONE);
  lv_obj_add_flag(menuList, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(menuList, LV_OBJ_FLAG_SCROLL_MOMENTUM);
  lv_obj_clear_flag(menuList, LV_OBJ_FLAG_SCROLL_ELASTIC);
  lv_obj_clear_flag(menuList, LV_OBJ_FLAG_SCROLL_CHAIN);
  lv_obj_clear_flag(menuList, LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_set_style_width(menuList, 3, LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_color(menuList, lv_color_hex(0x425064), LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_opa(menuList, LV_OPA_60, LV_PART_SCROLLBAR);
  lv_obj_set_style_radius(menuList, LV_RADIUS_CIRCLE, LV_PART_SCROLLBAR);

  struct MenuItem { const char *label; const char *description; Page destination; };
  constexpr MenuItem items[] = {
      {"PC", "PC principal", Page::Pc},
      {"SERVIDOR", "Metricas del servidor", Page::Server},
      {"TEMPORIZADOR", "Cuenta atras", Page::Timer},
      {"CRONOMETRO", "Tiempo transcurrido", Page::Stopwatch},
      {"PANTALLA", "Brillo y apagado", Page::Settings},
      {"ESFERAS", "Aspecto del reloj", Page::Faces},
      {"CONEXION", "Bluetooth y Wi-Fi", Page::Connection},
      {"SISTEMA", "EVO Watch", Page::System},
  };
  for (const MenuItem &item : items)
    createButton(menuList, item.label, item.description, item.destination);
}

lv_obj_t *WatchUi::menuDetail(Page destination) {
  for (size_t i = 0; i < kMenuItemCount; ++i)
    if (menuDestinations[i] == destination) return menuDetailLabels[i];
  return nullptr;
}

void WatchUi::createPcPage(lv_obj_t *root) {
  USBSerial.println("UI_BEGIN PC");
  USBSerial.println("PC_STEP 1 PAGE");
  lv_obj_t *page = createPage(root, kBackground);
  pages[indexOf(Page::Pc)] = page;
  USBSerial.println("PC_STEP 2 HEADER");
  createBackButton(page);
  pcRefreshButton = lv_button_create(page);
  lv_obj_set_size(pcRefreshButton, 194, 60);
  lv_obj_align(pcRefreshButton, LV_ALIGN_TOP_RIGHT, -28, 18);
  lv_obj_set_style_radius(pcRefreshButton, 20, 0);
  lv_obj_set_style_bg_color(pcRefreshButton, lv_color_hex(0x102A42), 0);
  lv_obj_set_style_bg_color(pcRefreshButton, lv_color_hex(0x17486F), LV_STATE_PRESSED);
  lv_obj_set_style_bg_opa(pcRefreshButton, LV_OPA_40, LV_STATE_DISABLED);
  lv_obj_add_flag(pcRefreshButton, LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_add_event_cb(pcRefreshButton, pcRefreshEvent, LV_EVENT_CLICKED, this);
  lv_obj_t *refreshLabel = createLabel(pcRefreshButton, &lv_font_montserrat_16, kAccentBlue, 170);
  lv_label_set_text(refreshLabel, "ACTUALIZAR");
  lv_obj_center(refreshLabel);
  lv_obj_add_state(pcRefreshButton, LV_STATE_DISABLED);

  USBSerial.println("PC_STEP 3 STATE");
  lv_obj_t *statusCard = lv_obj_create(page);
  lv_obj_set_size(statusCard, 354, 100);
  lv_obj_set_pos(statusCard, 28, 94);
  lv_obj_set_style_bg_color(statusCard, lv_color_hex(0x070B10), 0);
  lv_obj_set_style_border_width(statusCard, 3, 0);
  lv_obj_set_style_border_side(statusCard, LV_BORDER_SIDE_LEFT, 0);
  lv_obj_set_style_border_color(statusCard, lv_color_hex(kAccentBlue), 0);
  lv_obj_set_style_radius(statusCard, 22, 0);
  lv_obj_set_style_pad_all(statusCard, 0, 0);
  lv_obj_clear_flag(statusCard, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(statusCard, LV_OBJ_FLAG_GESTURE_BUBBLE);

  pcNameLabel = createLabel(statusCard, &lv_font_montserrat_18, kText, 180);
  lv_obj_set_height(pcNameLabel, 24);
  lv_label_set_long_mode(pcNameLabel, LV_LABEL_LONG_DOT);
  lv_obj_set_style_text_align(pcNameLabel, LV_TEXT_ALIGN_LEFT, 0);
  lv_label_set_text(pcNameLabel, "PC PRINCIPAL");
  lv_obj_align(pcNameLabel, LV_ALIGN_TOP_LEFT, 18, 13);
  pcStateLabel = createLabel(statusCard, &lv_font_montserrat_14, kMuted, 126);
  lv_obj_set_style_text_align(pcStateLabel, LV_TEXT_ALIGN_RIGHT, 0);
  lv_label_set_text(pcStateLabel, "SIN CONFIGURAR");
  lv_obj_align(pcStateLabel, LV_ALIGN_TOP_RIGHT, -16, 17);
  pcMetricsLabel = createLabel(statusCard, &lv_font_montserrat_14, kMuted, 318);
  lv_obj_set_style_text_align(pcMetricsLabel, LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_set_style_text_line_space(pcMetricsLabel, 7, 0);
  lv_label_set_text(pcMetricsLabel, "CPU --   RAM --   DISCO --\nACTIVO --   VOLUMEN --");
  lv_obj_align(pcMetricsLabel, LV_ALIGN_BOTTOM_LEFT, 18, -12);

  USBSerial.println("PC_STEP 4 METRICS");
  lv_obj_t *quickCaption = createLabel(page, &lv_font_montserrat_14, kMuted, 354);
  lv_obj_set_style_text_align(quickCaption, LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_set_style_text_letter_space(quickCaption, 1, 0);
  lv_label_set_text(quickCaption, "MULTIMEDIA Y VOLUMEN");
  lv_obj_set_pos(quickCaption, 28, 208);
  USBSerial.println("PC_STEP 5 MEDIA_VOLUME_MATRIX");
  static const char *const labels[] = {
      "ANTERIOR", "PLAY/PAUSA", "SIGUIENTE", "\n", "VOL -", "MUTE", "VOL +", ""};
  pcQuickActions = lv_buttonmatrix_create(page);
  lv_buttonmatrix_set_map(pcQuickActions, labels);
  lv_obj_set_size(pcQuickActions, 366, 128);
  lv_obj_set_pos(pcQuickActions, 22, 230);
  lv_obj_set_style_bg_color(pcQuickActions, lv_color_hex(kBackground), 0);
  lv_obj_set_style_border_width(pcQuickActions, 0, 0);
  lv_obj_set_style_pad_all(pcQuickActions, 6, 0);
  lv_obj_set_style_pad_row(pcQuickActions, 7, 0);
  lv_obj_set_style_pad_column(pcQuickActions, 7, 0);
  lv_obj_set_style_radius(pcQuickActions, 18, LV_PART_ITEMS);
  lv_obj_set_style_bg_color(pcQuickActions, lv_color_hex(0x0B1016), LV_PART_ITEMS);
  lv_obj_set_style_bg_color(pcQuickActions, lv_color_hex(0x17354D), LV_PART_ITEMS | LV_STATE_PRESSED);
  lv_obj_set_style_border_width(pcQuickActions, 1, LV_PART_ITEMS);
  lv_obj_set_style_border_color(pcQuickActions, lv_color_hex(0x1B2B39), LV_PART_ITEMS);
  lv_obj_set_style_text_font(pcQuickActions, &lv_font_montserrat_14, LV_PART_ITEMS);
  lv_obj_set_style_text_color(pcQuickActions, lv_color_hex(kText), LV_PART_ITEMS);
  lv_obj_add_event_cb(pcQuickActions, pcEvent, LV_EVENT_VALUE_CHANGED, this);
  USBSerial.println("PC_STEP 6 MATRIX_CALLBACK_DONE");
  USBSerial.println("PC_STEP 7 PAGE_ACTIONS");
  lv_obj_t *moreCaption = createLabel(page, &lv_font_montserrat_14, kMuted, 354);
  lv_obj_set_style_text_align(moreCaption, LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_set_style_text_letter_space(moreCaption, 1, 0);
  lv_label_set_text(moreCaption, "MAS CONTROLES");
  lv_obj_set_pos(moreCaption, 28, 370);
  static const char *const pageLabels[] = {"PRESENTACION", "BLOQUEAR", "SISTEMA", ""};
  pcPageActions = lv_buttonmatrix_create(page);
  lv_buttonmatrix_set_map(pcPageActions, pageLabels);
  lv_obj_set_size(pcPageActions, 366, 74);
  lv_obj_set_pos(pcPageActions, 22, 392);
  lv_obj_set_style_bg_color(pcPageActions, lv_color_hex(kBackground), 0);
  lv_obj_set_style_border_width(pcPageActions, 0, 0);
  lv_obj_set_style_pad_all(pcPageActions, 6, 0);
  lv_obj_set_style_pad_column(pcPageActions, 7, 0);
  lv_obj_set_style_radius(pcPageActions, 18, LV_PART_ITEMS);
  lv_obj_set_style_bg_color(pcPageActions, lv_color_hex(0x101923), LV_PART_ITEMS);
  lv_obj_set_style_bg_color(pcPageActions, lv_color_hex(0x1B3B55), LV_PART_ITEMS | LV_STATE_PRESSED);
  lv_obj_set_style_border_width(pcPageActions, 1, LV_PART_ITEMS);
  lv_obj_set_style_border_color(pcPageActions, lv_color_hex(0x213547), LV_PART_ITEMS);
  lv_obj_set_style_text_font(pcPageActions, &lv_font_montserrat_14, LV_PART_ITEMS);
  lv_obj_set_style_text_color(pcPageActions, lv_color_hex(kText), LV_PART_ITEMS);
  lv_obj_add_event_cb(pcPageActions, pcNavigationEvent, LV_EVENT_VALUE_CHANGED, this);
  USBSerial.println("PC_STEP 8 PAGE_ACTIONS_DONE");
  USBSerial.printf("PC_MEMORY_CHECK_AFTER_BUILD FREE_HEAP=%lu MIN_FREE_HEAP=%lu PC_CANARY_A=%08lX PC_CANARY_B=%08lX HEAP_OK=%u\n",
                   static_cast<unsigned long>(ESP.getFreeHeap()), static_cast<unsigned long>(ESP.getMinFreeHeap()),
                   static_cast<unsigned long>(pcCanaryA), static_cast<unsigned long>(pcCanaryB),
                   heap_caps_check_integrity_all(false));
  USBSerial.println("UI_END PC");
}

void WatchUi::createPcPresentationPage(lv_obj_t *root) {
  USBSerial.println("UI_BEGIN PC_PRESENTATION");
  lv_obj_t *page = createPage(root, kBackground);
  pages[indexOf(Page::PcPresentation)] = page;
  lv_obj_t *back = createBackButton(page);
  lv_obj_remove_event_cb(back, buttonEvent);
  lv_obj_add_event_cb(back, pcBackEvent, LV_EVENT_CLICKED, this);
  lv_obj_t *title = createLabel(page, &lv_font_montserrat_24, kText, 210);
  lv_label_set_text(title, "PRESENTACION");
  lv_obj_align(title, LV_ALIGN_TOP_RIGHT, -20, 35);
  lv_obj_t *subtitle = createLabel(page, &lv_font_montserrat_14, kAccentBlue, 354);
  lv_obj_set_style_text_letter_space(subtitle, 1, 0);
  lv_label_set_text(subtitle, "CONTROL DE DIAPOSITIVAS");
  lv_obj_align(subtitle, LV_ALIGN_TOP_MID, 0, 106);
  static const char *const labels[] = {"ANTERIOR", "\n", "SIGUIENTE", ""};
  pcPresentationActions = lv_buttonmatrix_create(page);
  lv_buttonmatrix_set_map(pcPresentationActions, labels);
  lv_obj_set_size(pcPresentationActions, 366, 282);
  lv_obj_set_pos(pcPresentationActions, 22, 142);
  lv_obj_set_style_bg_color(pcPresentationActions, lv_color_hex(kBackground), 0);
  lv_obj_set_style_border_width(pcPresentationActions, 0, 0);
  lv_obj_set_style_pad_all(pcPresentationActions, 6, 0);
  lv_obj_set_style_pad_row(pcPresentationActions, 12, 0);
  lv_obj_set_style_radius(pcPresentationActions, 24, LV_PART_ITEMS);
  lv_obj_set_style_bg_color(pcPresentationActions, lv_color_hex(0x0B1016), LV_PART_ITEMS);
  lv_obj_set_style_bg_color(pcPresentationActions, lv_color_hex(0x173F5E), LV_PART_ITEMS | LV_STATE_PRESSED);
  lv_obj_set_style_border_width(pcPresentationActions, 1, LV_PART_ITEMS);
  lv_obj_set_style_border_color(pcPresentationActions, lv_color_hex(0x213547), LV_PART_ITEMS);
  lv_obj_set_style_text_font(pcPresentationActions, &lv_font_montserrat_20, LV_PART_ITEMS);
  lv_obj_set_style_text_color(pcPresentationActions, lv_color_hex(kText), LV_PART_ITEMS);
  lv_obj_add_event_cb(pcPresentationActions, pcPresentationEvent, LV_EVENT_VALUE_CHANGED, this);
  USBSerial.println("UI_END PC_PRESENTATION");
}

void WatchUi::createPcSystemPage(lv_obj_t *root) {
  USBSerial.println("UI_BEGIN PC_SYSTEM");
  lv_obj_t *page = createPage(root, kBackground);
  pages[indexOf(Page::PcSystem)] = page;
  lv_obj_t *back = createBackButton(page);
  lv_obj_remove_event_cb(back, buttonEvent);
  lv_obj_add_event_cb(back, pcBackEvent, LV_EVENT_CLICKED, this);
  lv_obj_t *title = createLabel(page, &lv_font_montserrat_24, kText, 210);
  lv_label_set_text(title, "SISTEMA PC");
  lv_obj_align(title, LV_ALIGN_TOP_RIGHT, -20, 35);
  lv_obj_t *subtitle = createLabel(page, &lv_font_montserrat_14, kAccentBlue, 354);
  lv_obj_set_style_text_letter_space(subtitle, 1, 0);
  lv_label_set_text(subtitle, "SEGURIDAD DEL EQUIPO");
  lv_obj_align(subtitle, LV_ALIGN_TOP_MID, 0, 106);
  static const char *const labels[] = {"BLOQUEAR", "\n", "REINICIAR", "APAGAR", ""};
  pcSystemActions = lv_buttonmatrix_create(page);
  lv_buttonmatrix_set_map(pcSystemActions, labels);
  lv_obj_set_size(pcSystemActions, 366, 270);
  lv_obj_set_pos(pcSystemActions, 22, 142);
  lv_obj_set_style_bg_color(pcSystemActions, lv_color_hex(kBackground), 0);
  lv_obj_set_style_border_width(pcSystemActions, 0, 0);
  lv_obj_set_style_pad_all(pcSystemActions, 6, 0);
  lv_obj_set_style_pad_row(pcSystemActions, 12, 0);
  lv_obj_set_style_pad_column(pcSystemActions, 8, 0);
  lv_obj_set_style_radius(pcSystemActions, 24, LV_PART_ITEMS);
  lv_obj_set_style_bg_color(pcSystemActions, lv_color_hex(0x0B1016), LV_PART_ITEMS);
  lv_obj_set_style_bg_color(pcSystemActions, lv_color_hex(0x3E2B20), LV_PART_ITEMS | LV_STATE_PRESSED);
  lv_obj_set_style_border_width(pcSystemActions, 1, LV_PART_ITEMS);
  lv_obj_set_style_border_color(pcSystemActions, lv_color_hex(0x302A28), LV_PART_ITEMS);
  lv_obj_set_style_text_font(pcSystemActions, &lv_font_montserrat_18, LV_PART_ITEMS);
  lv_obj_set_style_text_color(pcSystemActions, lv_color_hex(kText), LV_PART_ITEMS);
  lv_obj_add_event_cb(pcSystemActions, pcSystemEvent, LV_EVENT_VALUE_CHANGED, this);

  lv_obj_t *systemHint = createLabel(page, &lv_font_montserrat_14, 0xFFB454, 354);
  lv_label_set_text(systemHint, "REINICIAR Y APAGAR PIDEN CONFIRMACION");
  lv_obj_align(systemHint, LV_ALIGN_TOP_MID, 0, 436);

  pcSystemDialog = lv_obj_create(page);
  lv_obj_set_size(pcSystemDialog, kWidth, kHeight);
  lv_obj_set_pos(pcSystemDialog, 0, 0);
  lv_obj_set_style_bg_color(pcSystemDialog, lv_color_hex(0x05070A), 0);
  lv_obj_set_style_bg_opa(pcSystemDialog, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(pcSystemDialog, 0, 0);
  lv_obj_set_style_radius(pcSystemDialog, 0, 0);
  lv_obj_clear_flag(pcSystemDialog, LV_OBJ_FLAG_SCROLLABLE);
  pcSystemDialogTitle = createLabel(pcSystemDialog, &lv_font_montserrat_28, 0xFFB454, 354);
  lv_label_set_text(pcSystemDialogTitle, "CONFIRMAR");
  lv_obj_align(pcSystemDialogTitle, LV_ALIGN_TOP_MID, 0, 76);
  lv_obj_t *warning = createLabel(pcSystemDialog, &lv_font_montserrat_16, kMuted, 340);
  lv_label_set_text(warning, "Mantener pulsado 1,8 s.\nCancelar siempre esta disponible.");
  lv_obj_align(warning, LV_ALIGN_TOP_MID, 0, 138);
  pcSystemConfirmButton = lv_button_create(pcSystemDialog);
  lv_obj_set_size(pcSystemConfirmButton, 354, 84);
  lv_obj_align(pcSystemConfirmButton, LV_ALIGN_TOP_MID, 0, 230);
  lv_obj_set_style_radius(pcSystemConfirmButton, 24, 0);
  lv_obj_set_style_bg_color(pcSystemConfirmButton, lv_color_hex(0x48161D), 0);
  lv_obj_set_style_bg_color(pcSystemConfirmButton, lv_color_hex(0x7A3040), LV_STATE_PRESSED);
  pcSystemConfirmLabel = createLabel(pcSystemConfirmButton, &lv_font_montserrat_16, kText, 330);
  lv_label_set_text(pcSystemConfirmLabel, "MANTENER PARA CONFIRMAR");
  lv_obj_center(pcSystemConfirmLabel);
  lv_obj_add_event_cb(pcSystemConfirmButton, pcSystemConfirmEvent, LV_EVENT_ALL, this);
  pcSystemCancelButton = lv_button_create(pcSystemDialog);
  lv_obj_set_size(pcSystemCancelButton, 354, 72);
  lv_obj_align(pcSystemCancelButton, LV_ALIGN_TOP_MID, 0, 340);
  lv_obj_set_style_radius(pcSystemCancelButton, 24, 0);
  lv_obj_set_style_bg_color(pcSystemCancelButton, lv_color_hex(kPanel), 0);
  lv_obj_set_style_bg_color(pcSystemCancelButton, lv_color_hex(0x263544), LV_STATE_PRESSED);
  lv_obj_t *cancel = createLabel(pcSystemCancelButton, &lv_font_montserrat_16, kText, 330);
  lv_label_set_text(cancel, "CANCELAR");
  lv_obj_center(cancel);
  lv_obj_add_event_cb(pcSystemCancelButton, pcSystemConfirmEvent, LV_EVENT_CLICKED, this);
  lv_obj_add_flag(pcSystemDialog, LV_OBJ_FLAG_HIDDEN);
  USBSerial.println("UI_END PC_SYSTEM");
}

void WatchUi::createTimerPage(lv_obj_t *root) {
  lv_obj_t *page = createPage(root, kBackground);
  pages[indexOf(Page::Timer)] = page;
  createBackButton(page);
  lv_obj_t *title = createLabel(page, &lv_font_montserrat_28, kText);
  lv_label_set_text(title, "TEMPORIZADOR");
  lv_obj_align(title, LV_ALIGN_TOP_MID, 72, 34);
  timerValueLabel = createLabel(page, &lv_font_montserrat_48, kAccent, 350);
  lv_label_set_text(timerValueLabel, "LISTO");
  lv_obj_align(timerValueLabel, LV_ALIGN_TOP_MID, 0, 120);
  const char *options[] = {"1 MIN", "5 MIN", "10 MIN", "30 MIN"};
  for (uint8_t i = 0; i < 4; ++i) {
    timerButtons[i] = lv_button_create(page);
    lv_obj_set_size(timerButtons[i], 170, 70);
    lv_obj_set_pos(timerButtons[i], 29 + (i % 2) * 182, 204 + (i / 2) * 82);
    lv_obj_set_style_radius(timerButtons[i], 28, 0);
    lv_obj_set_style_bg_color(timerButtons[i], lv_color_hex(kPanel), 0);
    lv_obj_set_style_bg_color(timerButtons[i], lv_color_hex(kPanelPressed), LV_STATE_PRESSED);
    lv_obj_t *label = createLabel(timerButtons[i], &lv_font_montserrat_18, kText, 140);
    lv_label_set_text(label, options[i]);
    lv_obj_center(label);
    lv_obj_add_event_cb(timerButtons[i], timerEvent, LV_EVENT_CLICKED, this);
  }
  timerCancelButton = lv_button_create(page);
  lv_obj_set_size(timerCancelButton, 350, 64);
  lv_obj_align(timerCancelButton, LV_ALIGN_TOP_MID, 0, 380);
  lv_obj_set_style_radius(timerCancelButton, 24, 0);
  lv_obj_set_style_bg_color(timerCancelButton, lv_color_hex(0x32151A), 0);
  lv_obj_set_style_bg_color(timerCancelButton, lv_color_hex(0x5A242D), LV_STATE_PRESSED);
  lv_obj_t *cancelLabel = createLabel(timerCancelButton, &lv_font_montserrat_18, 0xFF8797, 300);
  lv_label_set_text(cancelLabel, "CANCELAR");
  lv_obj_center(cancelLabel);
  lv_obj_add_event_cb(timerCancelButton, timerEvent, LV_EVENT_CLICKED, this);
}

void WatchUi::createStopwatchPage(lv_obj_t *root) {
  lv_obj_t *page = createPage(root, kBackground);
  pages[indexOf(Page::Stopwatch)] = page;
  createBackButton(page);
  lv_obj_t *title = createLabel(page, &lv_font_montserrat_28, kText);
  lv_label_set_text(title, "CRONOMETRO");
  lv_obj_align(title, LV_ALIGN_TOP_MID, 72, 32);
  stopwatchValueLabel = createLabel(page, &lv_font_montserrat_48, kAccent, 350);
  lv_label_set_text(stopwatchValueLabel, "00:00");
  lv_obj_align(stopwatchValueLabel, LV_ALIGN_TOP_MID, 0, 132);
  const char *actions[] = {"INICIAR", "PAUSA", "REINICIAR"};
  for (uint8_t i = 0; i < 3; ++i) {
    stopwatchButtons[i] = lv_button_create(page);
    lv_obj_set_size(stopwatchButtons[i], i == 2 ? 350 : 170, i == 2 ? 64 : 76);
    if (i < 2) lv_obj_set_pos(stopwatchButtons[i], 29 + i * 182, 250);
    else lv_obj_align(stopwatchButtons[i], LV_ALIGN_TOP_MID, 0, 346);
    lv_obj_set_style_radius(stopwatchButtons[i], i == 2 ? 24 : 30, 0);
    lv_obj_set_style_bg_color(stopwatchButtons[i], lv_color_hex(i == 2 ? 0x32151A : kPanel), 0);
    lv_obj_set_style_bg_color(stopwatchButtons[i], lv_color_hex(kPanelPressed), LV_STATE_PRESSED);
    lv_obj_t *label = createLabel(stopwatchButtons[i], &lv_font_montserrat_18,
                                  i == 2 ? 0xFF8797 : kText, 300);
    lv_label_set_text(label, actions[i]);
    lv_obj_center(label);
    lv_obj_add_event_cb(stopwatchButtons[i], stopwatchEvent, LV_EVENT_CLICKED, this);
  }
}

void WatchUi::createServerPage(lv_obj_t *root) {
  lv_obj_t *page = createPage(root, kBackground);
  pages[indexOf(Page::Server)] = page;
  createBackButton(page);
  lv_obj_t *title = createLabel(page, &lv_font_montserrat_28, kText);
  lv_label_set_text(title, "SERVIDOR");
  lv_obj_align(title, LV_ALIGN_TOP_MID, 80, 32);

  lv_obj_t *content = lv_obj_create(page);
  lv_obj_set_size(content, 410, 420);
  lv_obj_set_pos(content, 0, 82);
  lv_obj_set_style_bg_opa(content, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(content, 0, 0);
  lv_obj_set_style_pad_all(content, 0, 0);
  lv_obj_set_scroll_dir(content, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(content, LV_SCROLLBAR_MODE_ACTIVE);
  lv_obj_set_style_width(content, 3, LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_color(content, lv_color_hex(kMuted), LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_opa(content, LV_OPA_50, LV_PART_SCROLLBAR);
  lv_obj_clear_flag(content, LV_OBJ_FLAG_SCROLL_CHAIN);

  serverStateLabel = createLabel(content, &lv_font_montserrat_20, kAccent, 350);
  lv_label_set_text(serverStateLabel, "SERVER  --");
  lv_obj_align(serverStateLabel, LV_ALIGN_TOP_MID, 0, 12);
  serverMessageLabel = createLabel(content, &lv_font_montserrat_16, kMuted, 350);
  lv_label_set_long_mode(serverMessageLabel, LV_LABEL_LONG_WRAP);
  lv_label_set_text(serverMessageLabel, "Servidor no configurado");
  lv_obj_align(serverMessageLabel, LV_ALIGN_TOP_MID, 0, 42);
  const char *metricNames[] = {"CPU", "TEMP", "RAM", "DISCO"};
  for (uint8_t i = 0; i < 4; ++i) {
    lv_obj_t *card = lv_obj_create(content);
    lv_obj_set_size(card, 164, 78);
    lv_obj_set_pos(card, 35 + (i % 2) * 176, 76 + (i / 2) * 88);
    lv_obj_set_style_bg_color(card, lv_color_hex(kPanel), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 22, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *caption = createLabel(card, &lv_font_montserrat_14, kMuted, 132);
    lv_label_set_text(caption, metricNames[i]);
    lv_obj_align(caption, LV_ALIGN_TOP_LEFT, 16, 10);
    serverMetricValueLabels[i] = createLabel(card, &lv_font_montserrat_20, kText, 132);
    lv_label_set_text(serverMetricValueLabels[i], "--");
    lv_obj_align(serverMetricValueLabels[i], LV_ALIGN_BOTTOM_LEFT, 16, -10);
  }
  serverUpdatedLabel = createLabel(content, &lv_font_montserrat_14, kMuted, 350);
  lv_label_set_text(serverUpdatedLabel, "Actualizado: --");
  lv_obj_align(serverUpdatedLabel, LV_ALIGN_TOP_MID, 0, 260);

  serverRefreshButton = lv_button_create(content);
  lv_obj_set_size(serverRefreshButton, 350, 64);
  lv_obj_align(serverRefreshButton, LV_ALIGN_TOP_MID, 0, 298);
  lv_obj_set_style_radius(serverRefreshButton, 24, 0);
  lv_obj_set_style_bg_color(serverRefreshButton, lv_color_hex(0x123A38), 0);
  lv_obj_set_style_bg_color(serverRefreshButton, lv_color_hex(0x15514C), LV_STATE_PRESSED);
  lv_obj_t *label = createLabel(serverRefreshButton, &lv_font_montserrat_18, kAccent, 310);
  lv_label_set_text(label, "ACTUALIZAR");
  lv_obj_center(label);
  lv_obj_add_event_cb(serverRefreshButton, serverEvent, LV_EVENT_CLICKED, this);

  lv_obj_t *separator = lv_obj_create(content);
  lv_obj_set_size(separator, 320, 2);
  lv_obj_align(separator, LV_ALIGN_TOP_MID, 0, 390);
  lv_obj_set_style_bg_color(separator, lv_color_hex(0x25303A), 0);
  lv_obj_set_style_bg_opa(separator, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(separator, 0, 0);
  lv_obj_clear_flag(separator, LV_OBJ_FLAG_SCROLLABLE);
  const char *controlLabels[] = {"REINICIAR SERVIDOR", "APAGAR SERVIDOR"};
  const uint32_t controlColors[] = {0x5A3E18, 0x4A2028};
  for (uint8_t i = 0; i < 2; ++i) {
    serverControlButtons[i] = lv_button_create(content);
    lv_obj_set_size(serverControlButtons[i], 350, 66);
    lv_obj_align(serverControlButtons[i], LV_ALIGN_TOP_MID, 0, 420 + i * 80);
    lv_obj_set_style_radius(serverControlButtons[i], 22, 0);
    lv_obj_set_style_bg_color(serverControlButtons[i], lv_color_hex(controlColors[i]), 0);
    lv_obj_set_style_bg_color(serverControlButtons[i], lv_color_hex(i ? 0x6B2935 : 0x745322), LV_STATE_PRESSED);
    lv_obj_t *controlLabel = createLabel(serverControlButtons[i], &lv_font_montserrat_18,
                                         i ? 0xFF8797 : 0xFFD18A, 310);
    lv_label_set_text(controlLabel, controlLabels[i]);
    lv_obj_center(controlLabel);
    lv_obj_add_event_cb(serverControlButtons[i], serverControlEvent, LV_EVENT_CLICKED, this);
  }
  lv_obj_t *bottomSpace = lv_obj_create(content);
  lv_obj_set_size(bottomSpace, 1, 1);
  lv_obj_set_pos(bottomSpace, 0, 586);
  lv_obj_set_style_bg_opa(bottomSpace, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(bottomSpace, 0, 0);

  serverControlDialog = lv_obj_create(page);
  lv_obj_set_size(serverControlDialog, 390, 400);
  lv_obj_align(serverControlDialog, LV_ALIGN_CENTER, 0, 35);
  lv_obj_set_style_bg_color(serverControlDialog, lv_color_hex(0x090D12), 0);
  lv_obj_set_style_bg_opa(serverControlDialog, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(serverControlDialog, lv_color_hex(0x303B46), 0);
  lv_obj_set_style_border_width(serverControlDialog, 2, 0);
  lv_obj_set_style_radius(serverControlDialog, 28, 0);
  lv_obj_clear_flag(serverControlDialog, LV_OBJ_FLAG_SCROLLABLE);
  serverControlDialogTitle = createLabel(serverControlDialog, &lv_font_montserrat_24, kText, 340);
  lv_obj_align(serverControlDialogTitle, LV_ALIGN_TOP_MID, 0, 34);
  lv_obj_t *warning = createLabel(serverControlDialog, &lv_font_montserrat_16, kMuted, 330);
  lv_label_set_long_mode(warning, LV_LABEL_LONG_WRAP);
  lv_label_set_text(warning, "Mantén pulsado para confirmar.\nLa acción no se puede deshacer desde el reloj.");
  lv_obj_align(warning, LV_ALIGN_TOP_MID, 0, 90);
  serverControlConfirmButton = lv_button_create(serverControlDialog);
  lv_obj_set_size(serverControlConfirmButton, 330, 78);
  lv_obj_align(serverControlConfirmButton, LV_ALIGN_TOP_MID, 0, 178);
  lv_obj_set_style_radius(serverControlConfirmButton, 24, 0);
  lv_obj_set_style_bg_color(serverControlConfirmButton, lv_color_hex(0x4A2028), 0);
  lv_obj_set_style_bg_color(serverControlConfirmButton, lv_color_hex(0x7A3040), LV_STATE_PRESSED);
  serverControlConfirmLabel = createLabel(serverControlConfirmButton, &lv_font_montserrat_16, 0xFF8797, 300);
  lv_obj_center(serverControlConfirmLabel);
  lv_obj_add_event_cb(serverControlConfirmButton, serverControlEvent, LV_EVENT_ALL, this);
  serverControlCancelButton = lv_button_create(serverControlDialog);
  lv_obj_set_size(serverControlCancelButton, 330, 66);
  lv_obj_align(serverControlCancelButton, LV_ALIGN_TOP_MID, 0, 280);
  lv_obj_set_style_radius(serverControlCancelButton, 22, 0);
  lv_obj_set_style_bg_color(serverControlCancelButton, lv_color_hex(kPanel), 0);
  lv_obj_set_style_bg_color(serverControlCancelButton, lv_color_hex(0x263544), LV_STATE_PRESSED);
  lv_obj_t *cancelLabel = createLabel(serverControlCancelButton, &lv_font_montserrat_18, kText, 300);
  lv_label_set_text(cancelLabel, "CANCELAR");
  lv_obj_center(cancelLabel);
  lv_obj_add_event_cb(serverControlCancelButton, serverControlEvent, LV_EVENT_CLICKED, this);
  lv_obj_add_flag(serverControlDialog, LV_OBJ_FLAG_HIDDEN);
}

void WatchUi::createSettingsPage(lv_obj_t *root) {
  lv_obj_t *page = createPage(root, kBackground);
  pages[indexOf(Page::Settings)] = page;
  createBackButton(page);
  lv_obj_t *title = createLabel(page, &lv_font_montserrat_28, kText);
  lv_label_set_text(title, "PANTALLA");
  lv_obj_align(title, LV_ALIGN_TOP_MID, 80, 32);
  settingsValue = createLabel(page, &lv_font_montserrat_16, kMuted);
  lv_label_set_text(settingsValue, "BRILLO");
  lv_obj_align(settingsValue, LV_ALIGN_TOP_MID, 0, 112);
  const char *levels[] = {"BAJO", "MEDIO", "ALTO"};
  for (uint8_t i = 0; i < 3; ++i) {
    brightnessButtons[i] = lv_button_create(page);
    lv_obj_set_size(brightnessButtons[i], 108, 64);
    lv_obj_set_pos(brightnessButtons[i], 31 + i * 120, 142);
    lv_obj_set_style_radius(brightnessButtons[i], 18, 0);
    lv_obj_set_style_bg_color(brightnessButtons[i], lv_color_hex(kPanel), 0);
    lv_obj_set_style_bg_color(brightnessButtons[i], lv_color_hex(kAccentBlue), LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(brightnessButtons[i], lv_color_hex(0x15514C), LV_STATE_CHECKED);
    lv_obj_add_flag(brightnessButtons[i], LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_t *label = createLabel(brightnessButtons[i], &lv_font_montserrat_16, kText, 80);
    lv_label_set_text(label, levels[i]);
    lv_obj_center(label);
    lv_obj_add_event_cb(brightnessButtons[i], brightnessEvent, LV_EVENT_CLICKED, this);
  }

  lv_obj_t *timeoutTitle = createLabel(page, &lv_font_montserrat_16, kMuted);
  lv_label_set_text(timeoutTitle, "TIEMPO DE PANTALLA");
  lv_obj_align(timeoutTitle, LV_ALIGN_TOP_MID, 0, 232);
  const char *timeouts[] = {"15 S", "30 S", "60 S", "SIEMPRE"};
  for (uint8_t i = 0; i < 4; ++i) {
    timeoutButtons[i] = lv_button_create(page);
    lv_obj_set_size(timeoutButtons[i], 170, 64);
    lv_obj_set_pos(timeoutButtons[i], 29 + (i % 2) * 182, 264 + (i / 2) * 76);
    lv_obj_set_style_radius(timeoutButtons[i], 20, 0);
    lv_obj_set_style_bg_color(timeoutButtons[i], lv_color_hex(kPanel), 0);
    lv_obj_set_style_bg_color(timeoutButtons[i], lv_color_hex(kAccentBlue), LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(timeoutButtons[i], lv_color_hex(0x15514C), LV_STATE_CHECKED);
    lv_obj_add_flag(timeoutButtons[i], LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_t *label = createLabel(timeoutButtons[i], &lv_font_montserrat_14, kText, 130);
    lv_label_set_text(label, timeouts[i]);
    lv_obj_center(label);
    lv_obj_add_event_cb(timeoutButtons[i], timeoutEvent, LV_EVENT_CLICKED, this);
  }
}

void WatchUi::createFacesPage(lv_obj_t *root) {
  lv_obj_t *page = createPage(root, kBackground);
  pages[indexOf(Page::Faces)] = page;
  createBackButton(page);
  lv_obj_t *title = createLabel(page, &lv_font_montserrat_28, kText);
  lv_label_set_text(title, "ESFERAS");
  lv_obj_align(title, LV_ALIGN_TOP_MID, 80, 32);

  facesCarousel = lv_obj_create(page);
  lv_obj_set_size(facesCarousel, 390, 300);
  lv_obj_align(facesCarousel, LV_ALIGN_TOP_MID, 0, 104);
  lv_obj_set_style_bg_opa(facesCarousel, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(facesCarousel, 0, 0);
  lv_obj_set_style_radius(facesCarousel, 0, 0);
  lv_obj_set_style_pad_top(facesCarousel, 12, 0);
  lv_obj_set_style_pad_bottom(facesCarousel, 28, 0);
  lv_obj_set_style_pad_left(facesCarousel, 40, 0);
  lv_obj_set_style_pad_right(facesCarousel, 40, 0);
  lv_obj_set_style_pad_column(facesCarousel, 16, 0);
  lv_obj_set_flex_flow(facesCarousel, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(facesCarousel, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_scroll_dir(facesCarousel, LV_DIR_HOR);
  lv_obj_set_scroll_snap_x(facesCarousel, LV_SCROLL_SNAP_CENTER);
  lv_obj_set_scrollbar_mode(facesCarousel, LV_SCROLLBAR_MODE_ACTIVE);
  lv_obj_add_flag(facesCarousel, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(facesCarousel, LV_OBJ_FLAG_SCROLL_MOMENTUM);
  lv_obj_clear_flag(facesCarousel, LV_OBJ_FLAG_SCROLL_ELASTIC);
  lv_obj_clear_flag(facesCarousel, LV_OBJ_FLAG_SCROLL_CHAIN);
  lv_obj_clear_flag(facesCarousel, LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_set_style_height(facesCarousel, 3, LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_color(facesCarousel, lv_color_hex(0x425064), LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_opa(facesCarousel, LV_OPA_60, LV_PART_SCROLLBAR);
  lv_obj_set_style_radius(facesCarousel, LV_RADIUS_CIRCLE, LV_PART_SCROLLBAR);

  const char *names[] = {"EVO DIGITAL", "MINIMAL", "EVO SERVER"};
  for (uint8_t i = 0; i < 3; ++i) {
    faceButtons[i] = lv_button_create(facesCarousel);
    lv_obj_set_size(faceButtons[i], 310, 250);
    lv_obj_set_flex_grow(faceButtons[i], 0);
    lv_obj_set_style_radius(faceButtons[i], 22, 0);
    lv_obj_set_style_bg_color(faceButtons[i], lv_color_hex(kPanel), 0);
    lv_obj_set_style_bg_color(faceButtons[i], lv_color_hex(kPanelPressed), LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(faceButtons[i], lv_color_hex(0x123A38), LV_STATE_CHECKED);
    lv_obj_set_style_border_width(faceButtons[i], 1, LV_STATE_CHECKED);
    lv_obj_set_style_border_color(faceButtons[i], lv_color_hex(kAccent), LV_STATE_CHECKED);
    lv_obj_clear_flag(faceButtons[i], LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *label = createLabel(faceButtons[i], &lv_font_montserrat_18, i ? kText : kAccent, 280);
    lv_label_set_text(label, names[i]);
    lv_obj_center(label);
    lv_obj_add_event_cb(faceButtons[i], faceEvent, LV_EVENT_CLICKED, this);
  }
  lv_obj_t *hint = createLabel(page, &lv_font_montserrat_14, kMuted, 350);
  lv_label_set_text(hint, "DESLIZA IZQUIERDA / DERECHA");
  lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -38);
}

void WatchUi::createSystemPage(lv_obj_t *root) {
  lv_obj_t *page = createPage(root, kBackground);
  pages[indexOf(Page::System)] = page;
  createBackButton(page);
  lv_obj_t *title = createLabel(page, &lv_font_montserrat_28, kText);
  lv_label_set_text(title, "SISTEMA");
  lv_obj_align(title, LV_ALIGN_TOP_MID, 80, 32);

  lv_obj_t *card = lv_obj_create(page);
  lv_obj_set_size(card, 350, 340);
  lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 104);
  lv_obj_set_style_bg_color(card, lv_color_hex(kPanel), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(card, 0, 0);
  lv_obj_set_style_radius(card, 26, 0);
  lv_obj_set_style_pad_all(card, 22, 0);
  lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
  systemDetails = createLabel(card, &lv_font_montserrat_18, kText, 306);
  lv_label_set_text(systemDetails, "EVO WATCH\nCargando...");
  lv_obj_set_style_text_line_space(systemDetails, 11, 0);
  lv_obj_align(systemDetails, LV_ALIGN_TOP_LEFT, 0, 0);
}

void WatchUi::createConnectionPage(lv_obj_t *root) {
  lv_obj_t *page = createPage(root, kBackground);
  pages[indexOf(Page::Connection)] = page;
  createBackButton(page);
  lv_obj_t *title = createLabel(page, &lv_font_montserrat_28, kText);
  lv_label_set_text(title, "CONEXION");
  lv_obj_align(title, LV_ALIGN_TOP_MID, 80, 32);

  bluetoothButton = lv_button_create(page);
  lv_obj_set_size(bluetoothButton, 350, 62);
  lv_obj_align(bluetoothButton, LV_ALIGN_TOP_MID, 0, 176);
  lv_obj_set_style_radius(bluetoothButton, 24, 0);
  lv_obj_set_style_bg_color(bluetoothButton, lv_color_hex(kPanel), 0);
  lv_obj_set_style_bg_color(bluetoothButton, lv_color_hex(kAccentBlue), LV_STATE_PRESSED);
  lv_obj_t *bleLabel = createLabel(bluetoothButton, &lv_font_montserrat_16, kText, 310);
  lv_label_set_text(bleLabel, "BLUETOOTH   OFF");
  lv_obj_center(bleLabel);
  lv_obj_add_event_cb(bluetoothButton, connectivityEvent, LV_EVENT_CLICKED, this);

  wifiButton = lv_button_create(page);
  lv_obj_set_size(wifiButton, 350, 62);
  lv_obj_align(wifiButton, LV_ALIGN_TOP_MID, 0, 244);
  lv_obj_set_style_radius(wifiButton, 24, 0);
  lv_obj_set_style_bg_color(wifiButton, lv_color_hex(kPanel), 0);
  lv_obj_set_style_bg_color(wifiButton, lv_color_hex(kAccentBlue), LV_STATE_PRESSED);
  lv_obj_t *wifiLabel = createLabel(wifiButton, &lv_font_montserrat_16, kText, 310);
  lv_label_set_text(wifiLabel, "WI-FI   OFF");
  lv_obj_center(wifiLabel);
  lv_obj_add_event_cb(wifiButton, connectivityEvent, LV_EVENT_CLICKED, this);

  pairingButton = lv_button_create(page);
  lv_obj_set_size(pairingButton, 350, 62);
  lv_obj_align(pairingButton, LV_ALIGN_TOP_MID, 0, 312);
  lv_obj_set_style_radius(pairingButton, 24, 0);
  lv_obj_set_style_bg_color(pairingButton, lv_color_hex(kPanel), 0);
  lv_obj_set_style_bg_color(pairingButton, lv_color_hex(kAccentBlue), LV_STATE_PRESSED);
  lv_obj_t *pairingLabel = createLabel(pairingButton, &lv_font_montserrat_16, kText, 310);
  lv_label_set_text(pairingLabel, "EMPAREJAR MOVIL");
  lv_obj_center(pairingLabel);
  lv_obj_add_event_cb(pairingButton, connectivityEvent, LV_EVENT_CLICKED, this);

  clearBondsButton = lv_button_create(page);
  lv_obj_set_size(clearBondsButton, 350, 62);
  lv_obj_align(clearBondsButton, LV_ALIGN_TOP_MID, 0, 380);
  lv_obj_set_style_radius(clearBondsButton, 24, 0);
  lv_obj_set_style_bg_color(clearBondsButton, lv_color_hex(kPanel), 0);
  lv_obj_set_style_bg_color(clearBondsButton, lv_color_hex(0x5A2430), LV_STATE_PRESSED);
  lv_obj_t *clearLabel = createLabel(clearBondsButton, &lv_font_montserrat_16, kText, 310);
  lv_label_set_text(clearLabel, "BORRAR VINCULOS");
  lv_obj_center(clearLabel);
  lv_obj_add_event_cb(clearBondsButton, connectivityEvent, LV_EVENT_CLICKED, this);

  connectionDetails = createLabel(page, &lv_font_montserrat_16, kMuted, 350);
  lv_label_set_text(connectionDetails, "Bluetooth desactivado");
  lv_obj_set_style_text_line_space(connectionDetails, 2, 0);
  lv_obj_align(connectionDetails, LV_ALIGN_TOP_MID, 0, 92);

  bondDialog = lv_obj_create(page);
  lv_obj_set_size(bondDialog, 370, 230);
  lv_obj_center(bondDialog);
  lv_obj_set_style_radius(bondDialog, 24, 0);
  lv_obj_set_style_bg_color(bondDialog, lv_color_hex(0x101216), 0);
  lv_obj_set_style_border_color(bondDialog, lv_color_hex(0xFF5D73), 0);
  lv_obj_set_style_border_width(bondDialog, 2, 0);
  lv_obj_clear_flag(bondDialog, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *dialogText = createLabel(bondDialog, &lv_font_montserrat_18, kText, 320);
  lv_label_set_text(dialogText, "Eliminar dispositivos\nvinculados?");
  lv_obj_align(dialogText, LV_ALIGN_TOP_MID, 0, 28);
  bondCancelButton = lv_button_create(bondDialog);
  lv_obj_set_size(bondCancelButton, 140, 54);
  lv_obj_align(bondCancelButton, LV_ALIGN_BOTTOM_LEFT, 10, -12);
  lv_obj_set_style_radius(bondCancelButton, 16, 0);
  lv_obj_set_style_bg_color(bondCancelButton, lv_color_hex(kPanel), 0);
  lv_obj_t *cancelLabel = createLabel(bondCancelButton, &lv_font_montserrat_14, kText, 110);
  lv_label_set_text(cancelLabel, "CANCELAR"); lv_obj_center(cancelLabel);
  lv_obj_add_event_cb(bondCancelButton, bondDialogEvent, LV_EVENT_CLICKED, this);
  bondDeleteButton = lv_button_create(bondDialog);
  lv_obj_set_size(bondDeleteButton, 140, 54);
  lv_obj_align(bondDeleteButton, LV_ALIGN_BOTTOM_RIGHT, -10, -12);
  lv_obj_set_style_radius(bondDeleteButton, 16, 0);
  lv_obj_set_style_bg_color(bondDeleteButton, lv_color_hex(0x7A2030), 0);
  lv_obj_t *deleteLabel = createLabel(bondDeleteButton, &lv_font_montserrat_14, kText, 110);
  lv_label_set_text(deleteLabel, "ELIMINAR"); lv_obj_center(deleteLabel);
  lv_obj_add_event_cb(bondDeleteButton, bondDialogEvent, LV_EVENT_CLICKED, this);
  lv_obj_add_flag(bondDialog, LV_OBJ_FLAG_HIDDEN);
}

void WatchUi::begin(lv_obj_t *root, HardwarePlatform *hardwarePlatform,
                    ConnectivityService *connectivityService,
                    DisplayPowerService *displayPowerService, ServerService *serverService, PcService *pcService) {
  USBSerial.println("EVO_UI ENTER");
  hardware = hardwarePlatform;
  connectivity = connectivityService;
  displayPower = displayPowerService;
  server = serverService;
  pc = pcService;
  const uint32_t heapBefore = ESP.getFreeHeap();
  USBSerial.println("EVO_UI GESTURE");
  hardware->setGestureCallback(hardwareGesture, this);
  USBSerial.println("EVO_UI INDEV");
  for (lv_indev_t *indev = lv_indev_get_next(nullptr); indev; indev = lv_indev_get_next(indev)) {
    if (lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER) {
      lv_indev_set_scroll_limit(indev, 12);
      lv_indev_set_scroll_throw(indev, 30);
    }
  }
  lv_obj_set_style_bg_color(root, lv_color_black(), 0);
  lv_obj_set_style_pad_all(root, 0, 0);
  lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);
  USBSerial.printf("WATCH_UI_BEGIN FREE_HEAP=%lu MIN_FREE_HEAP=%lu\n", static_cast<unsigned long>(heapBefore), static_cast<unsigned long>(ESP.getMinFreeHeap()));
  USBSerial.println("UI_BEGIN CLOCK");
  createClockPage(root);
  USBSerial.println("UI_END CLOCK");
  USBSerial.println("UI_BEGIN MENU");
  createMenuPage(root);
  USBSerial.println("UI_END MENU");
  createPcPage(root);
  createPcPresentationPage(root);
  createPcSystemPage(root);
  USBSerial.println("UI_BEGIN SERVER");
  createServerPage(root);
  USBSerial.println("UI_END SERVER");
  USBSerial.println("UI_BEGIN SETTINGS");
  createSettingsPage(root);
  USBSerial.println("UI_END SETTINGS");
  USBSerial.println("UI_BEGIN FACES");
  createFacesPage(root);
  USBSerial.println("UI_END FACES");
  USBSerial.println("UI_BEGIN CONNECTION");
  createConnectionPage(root);
  USBSerial.println("UI_END CONNECTION");
  USBSerial.println("UI_BEGIN TIMER");
  createTimerPage(root);
  USBSerial.println("UI_END TIMER");
  USBSerial.println("UI_BEGIN STOPWATCH");
  createStopwatchPage(root);
  USBSerial.println("UI_END STOPWATCH");
  USBSerial.println("UI_BEGIN SYSTEM");
  createSystemPage(root);
  USBSerial.println("UI_END SYSTEM");
  USBSerial.println("UI_BEGIN PREFERENCES");
  // Reuse the already-open evo_display handle; WatchUi must not own another
  // Preferences instance or write through an unopened NVS handle.
  const uint8_t savedFace = displayPower ? displayPower->watchFaceOption() :
                                           static_cast<uint8_t>(Face::EvoDigital);
  USBSerial.printf("UI_FACE_SAVED=%u\n", savedFace);
  USBSerial.println("UI_END PREFERENCES");
  USBSerial.printf("PC_MEMORY_CHECK_BEFORE_APPLY FREE_HEAP=%lu MIN_FREE_HEAP=%lu PC_CANARY_A=%08lX PC_CANARY_B=%08lX HEAP_OK=%u\n",
                   static_cast<unsigned long>(ESP.getFreeHeap()), static_cast<unsigned long>(ESP.getMinFreeHeap()),
                   static_cast<unsigned long>(pcCanaryA), static_cast<unsigned long>(pcCanaryB),
                   heap_caps_check_integrity_all(false));
  USBSerial.println("UI_BEGIN APPLY_FACE");
  applyFace(savedFace <= static_cast<uint8_t>(Face::EvoServer) ? static_cast<Face>(savedFace) : Face::EvoDigital);
  USBSerial.println("UI_END APPLY_FACE");
  USBSerial.println("UI_BEGIN SHOW_CLOCK");
  show(Page::Clock);
  USBSerial.println("UI_END SHOW_CLOCK");
  USBSerial.println("UI_BEGIN UPDATE_CONNECTIVITY");
  updateConnectivity();
  USBSerial.println("UI_END UPDATE_CONNECTIVITY");
  USBSerial.println("UI_BEGIN UPDATE_SERVER");
  updateServer();
  USBSerial.println("UI_END UPDATE_SERVER");
  if (displayPower) {
    lv_obj_add_state(brightnessButtons[static_cast<uint8_t>(displayPower->brightnessLevel())], LV_STATE_CHECKED);
    lv_obj_add_state(timeoutButtons[static_cast<uint8_t>(displayPower->timeoutOption())], LV_STATE_CHECKED);
  }
  const uint32_t heapAfter = ESP.getFreeHeap();
  USBSerial.printf("WATCH_UI_END FREE_HEAP=%lu MIN_FREE_HEAP=%lu UI_HEAP_BEFORE=%lu UI_HEAP_AFTER=%lu OBJECTS=%lu\n",
                   static_cast<unsigned long>(heapAfter), static_cast<unsigned long>(ESP.getMinFreeHeap()),
                   static_cast<unsigned long>(heapBefore), static_cast<unsigned long>(heapAfter),
                   static_cast<unsigned long>(heapBefore >= heapAfter ? heapBefore - heapAfter : 0));
}

void WatchUi::show(Page page) {
  previousPage = currentPage;
  currentPage = page;
  for (uint8_t i = 0; i < indexOf(Page::Count); ++i) {
    if (!pages[i]) continue;
    if (i == indexOf(page)) { lv_obj_clear_flag(pages[i], LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(pages[i]); }
    else { lv_obj_add_flag(pages[i], LV_OBJ_FLAG_HIDDEN); }
  }
  if (page == Page::Faces && facesCarousel)
    lv_obj_scroll_to_view(faceButtons[static_cast<uint8_t>(currentFace)], LV_ANIM_OFF);
}

void WatchUi::hardwareGesture(HardwarePlatform::Gesture gesture, void *context) {
  WatchUi *ui = static_cast<WatchUi *>(context);
  if (ui->currentPage != Page::Clock) return;
  if (gesture == HardwarePlatform::Gesture::Up) ui->show(Page::Menu);
  else if (gesture == HardwarePlatform::Gesture::Left)
    ui->setFace(static_cast<Face>((static_cast<uint8_t>(ui->currentFace) + 1) % 3));
  else if (gesture == HardwarePlatform::Gesture::Right)
    ui->setFace(static_cast<Face>((static_cast<uint8_t>(ui->currentFace) + 2) % 3));
}

void WatchUi::buttonEvent(lv_event_t *event) {
  WatchUi *ui = static_cast<WatchUi *>(lv_event_get_user_data(event));
  lv_obj_t *target = static_cast<lv_obj_t *>(lv_event_get_target(event));
  if (target == ui->menuHotspot) { ui->show(Page::Menu); return; }
  if (target == ui->menuBackButton) { ui->show(Page::Clock); return; }
  for (size_t i = 0; i < kMenuItemCount; ++i)
    if (target == ui->menuButtons[i]) { ui->show(ui->menuDestinations[i]); return; }
  ui->show(Page::Menu);
}

void WatchUi::serverEvent(lv_event_t *event) {
  WatchUi *ui = static_cast<WatchUi *>(lv_event_get_user_data(event));
  if (!ui->server || !ui->connectivity) return;
  ui->server->requestRefresh(ui->connectivity->wifiState() == RadioState::Connected);
  ui->updateServer();
}

void WatchUi::pcEvent(lv_event_t *event) {
  WatchUi *ui = static_cast<WatchUi *>(lv_event_get_user_data(event));
  if (!ui->pc || !ui->connectivity) return;
  if (!ui->pc->snapshot().configured) return;
  static constexpr PcAction actions[kPcQuickActionCount] = {
      PcAction::MediaPrevious, PcAction::MediaPlayPause, PcAction::MediaNext,
      PcAction::VolumeDown, PcAction::Mute, PcAction::VolumeUp};
  lv_obj_t *target = static_cast<lv_obj_t *>(lv_event_get_target(event));
  if (target != ui->pcQuickActions) return;
  const uint32_t selected = lv_buttonmatrix_get_selected_button(target);
  if (selected >= kPcQuickActionCount) return;
  ui->pc->requestAction(actions[selected], ui->connectivity->wifiState() == RadioState::Connected);
  ui->updateConnectivity();
}

void WatchUi::pcRefreshEvent(lv_event_t *event) {
  WatchUi *ui = static_cast<WatchUi *>(lv_event_get_user_data(event));
  if (!ui || !ui->pc || !ui->connectivity || !ui->pc->snapshot().configured) return;
  ui->pc->requestRefresh(ui->connectivity->wifiReadyForRequests());
  ui->updateConnectivity();
}

void WatchUi::pcNavigationEvent(lv_event_t *event) {
  WatchUi *ui = static_cast<WatchUi *>(lv_event_get_user_data(event));
  lv_obj_t *target = static_cast<lv_obj_t *>(lv_event_get_target(event));
  if (!ui || target != ui->pcPageActions) return;
  const uint32_t selected = lv_buttonmatrix_get_selected_button(target);
  if (selected >= kPcPageActionCount) return;
  if (selected == 0) { ui->show(Page::PcPresentation); return; }
  if (selected == 2) { ui->show(Page::PcSystem); return; }
  if (!ui->pc || !ui->connectivity || !ui->pc->snapshot().configured) return;
  ui->pc->requestAction(PcAction::SystemLock,
                        ui->connectivity->wifiState() == RadioState::Connected);
}

void WatchUi::pcPresentationEvent(lv_event_t *event) {
  WatchUi *ui = static_cast<WatchUi *>(lv_event_get_user_data(event));
  lv_obj_t *target = static_cast<lv_obj_t *>(lv_event_get_target(event));
  if (!ui || target != ui->pcPresentationActions || !ui->pc || !ui->connectivity ||
      !ui->pc->snapshot().configured) return;
  const uint32_t selected = lv_buttonmatrix_get_selected_button(target);
  if (selected >= kPcPresentationActionCount) return;
  static constexpr PcAction actions[kPcPresentationActionCount] = {
      PcAction::PresentationPrevious, PcAction::PresentationNext};
  ui->pc->requestAction(actions[selected],
                        ui->connectivity->wifiState() == RadioState::Connected);
}

void WatchUi::pcSystemEvent(lv_event_t *event) {
  WatchUi *ui = static_cast<WatchUi *>(lv_event_get_user_data(event));
  lv_obj_t *target = static_cast<lv_obj_t *>(lv_event_get_target(event));
  if (!ui || target != ui->pcSystemActions) return;
  const uint32_t selected = lv_buttonmatrix_get_selected_button(target);
  if (selected >= kPcSystemActionCount) return;
  if (selected == 0) {
    if (ui->pc && ui->connectivity && ui->pc->snapshot().configured)
      ui->pc->requestAction(PcAction::SystemLock,
                            ui->connectivity->wifiState() == RadioState::Connected);
    return;
  }
  ui->pcPendingSystemAction = selected == 1 ? PcAction::SystemReboot : PcAction::SystemShutdown;
  ui->pcSystemHoldStartedAt = 0;
  ui->pcSystemActionSent = false;
  if (ui->pcSystemDialogTitle)
    lv_label_set_text(ui->pcSystemDialogTitle,
                      selected == 1 ? "REINICIAR PC" : "APAGAR PC");
  if (ui->pcSystemConfirmLabel)
    lv_label_set_text(ui->pcSystemConfirmLabel,
                      selected == 1 ? "MANTENER PARA REINICIAR" : "MANTENER PARA APAGAR");
  if (ui->pcSystemDialog) {
    lv_obj_clear_flag(ui->pcSystemDialog, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(ui->pcSystemDialog);
  }
}

void WatchUi::pcSystemConfirmEvent(lv_event_t *event) {
  WatchUi *ui = static_cast<WatchUi *>(lv_event_get_user_data(event));
  if (!ui) return;
  lv_obj_t *target = static_cast<lv_obj_t *>(lv_event_get_target(event));
  const lv_event_code_t code = lv_event_get_code(event);
  if (target == ui->pcSystemCancelButton) {
    ui->pcSystemHoldStartedAt = 0;
    ui->pcSystemActionSent = false;
    if (ui->pcSystemDialog) lv_obj_add_flag(ui->pcSystemDialog, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  if (target != ui->pcSystemConfirmButton) return;
  if (code == LV_EVENT_PRESSED) {
    ui->pcSystemHoldStartedAt = millis();
    ui->pcSystemActionSent = false;
  } else if (code == LV_EVENT_PRESSING && !ui->pcSystemActionSent &&
             ui->pcSystemHoldStartedAt != 0 &&
             millis() - ui->pcSystemHoldStartedAt >= 1800UL) {
    ui->pcSystemActionSent = ui->pc && ui->connectivity && ui->pc->requestAction(
        ui->pcPendingSystemAction,
        ui->connectivity->wifiState() == RadioState::Connected, true);
    ui->pcSystemHoldStartedAt = 0;
    if (ui->pcSystemDialog) lv_obj_add_flag(ui->pcSystemDialog, LV_OBJ_FLAG_HIDDEN);
  } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
    ui->pcSystemHoldStartedAt = 0;
  }
}

void WatchUi::pcBackEvent(lv_event_t *event) {
  WatchUi *ui = static_cast<WatchUi *>(lv_event_get_user_data(event));
  if (ui) ui->show(Page::Pc);
}

void WatchUi::serverControlEvent(lv_event_t *event) {
  WatchUi *ui = static_cast<WatchUi *>(lv_event_get_user_data(event));
  lv_obj_t *target = static_cast<lv_obj_t *>(lv_event_get_target(event));
  const lv_event_code_t code = lv_event_get_code(event);
  if (!ui->server || !ui->connectivity) return;
  if (target == ui->serverControlButtons[0] || target == ui->serverControlButtons[1]) {
    ui->serverControlAction = target == ui->serverControlButtons[0] ?
        ServerControlAction::Reboot : ServerControlAction::Shutdown;
    ui->serverControlSent = false;
    ui->serverControlHoldStartedAt = 0;
    lv_label_set_text(ui->serverControlDialogTitle,
                      ui->serverControlAction == ServerControlAction::Reboot ?
                      "REINICIAR SERVER" : "APAGAR SERVER");
    lv_label_set_text(ui->serverControlConfirmLabel,
                      ui->serverControlAction == ServerControlAction::Reboot ?
                      "MANTÉN PARA REINICIAR" : "MANTÉN PARA APAGAR");
    lv_obj_clear_flag(ui->serverControlDialog, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(ui->serverControlDialog);
    return;
  }
  if (target == ui->serverControlCancelButton) {
    ui->serverControlAction = ServerControlAction::None;
    ui->serverControlHoldStartedAt = 0;
    lv_obj_add_flag(ui->serverControlDialog, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  if (target != ui->serverControlConfirmButton) return;
  if (code == LV_EVENT_PRESSED) {
    ui->serverControlHoldStartedAt = millis();
    ui->serverControlSent = false;
  } else if (code == LV_EVENT_PRESSING && !ui->serverControlSent &&
             ui->serverControlHoldStartedAt != 0 &&
             millis() - ui->serverControlHoldStartedAt >= 1800UL) {
    ui->serverControlSent = ui->server->requestControl(
        ui->serverControlAction, ui->connectivity->wifiState() == RadioState::Connected);
    ui->serverControlHoldStartedAt = 0;
    lv_obj_add_flag(ui->serverControlDialog, LV_OBJ_FLAG_HIDDEN);
    ui->updateServer();
  } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
    ui->serverControlHoldStartedAt = 0;
  }
}

void WatchUi::timerEvent(lv_event_t *event) {
  WatchUi *ui = static_cast<WatchUi *>(lv_event_get_user_data(event));
  lv_obj_t *target = static_cast<lv_obj_t *>(lv_event_get_target(event));
  if (target == ui->timerCancelButton) {
    ui->timerActive = false;
    ui->timerFinished = false;
    ui->timerDeadline = 0;
    lv_label_set_text(ui->timerValueLabel, "LISTO");
    return;
  }
  constexpr uint32_t minutes[] = {1, 5, 10, 30};
  for (uint8_t i = 0; i < 4; ++i) {
    if (target != ui->timerButtons[i]) continue;
    ui->timerDeadline = millis() + minutes[i] * 60000UL;
    ui->timerActive = true;
    ui->timerFinished = false;
    lv_label_set_text_fmt(ui->timerValueLabel, "%lu:00", static_cast<unsigned long>(minutes[i]));
    return;
  }
}

void WatchUi::stopwatchEvent(lv_event_t *event) {
  WatchUi *ui = static_cast<WatchUi *>(lv_event_get_user_data(event));
  lv_obj_t *target = static_cast<lv_obj_t *>(lv_event_get_target(event));
  if (target == ui->stopwatchButtons[0] && !ui->stopwatchRunning) {
    ui->stopwatchStartedAt = millis();
    ui->stopwatchRunning = true;
  } else if (target == ui->stopwatchButtons[1] && ui->stopwatchRunning) {
    ui->stopwatchElapsedMs += millis() - ui->stopwatchStartedAt;
    ui->stopwatchRunning = false;
  } else if (target == ui->stopwatchButtons[2]) {
    ui->stopwatchRunning = false;
    ui->stopwatchElapsedMs = 0;
    ui->stopwatchStartedAt = 0;
    lv_label_set_text(ui->stopwatchValueLabel, "00:00");
  }
}

void WatchUi::brightnessEvent(lv_event_t *event) {
  WatchUi *ui = static_cast<WatchUi *>(lv_event_get_user_data(event));
  lv_obj_t *target = static_cast<lv_obj_t *>(lv_event_get_target(event));
  for (uint8_t i = 0; i < 3; ++i) if (target == ui->brightnessButtons[i]) {
    for (lv_obj_t *button : ui->brightnessButtons) lv_obj_clear_state(button, LV_STATE_CHECKED);
    lv_obj_add_state(target, LV_STATE_CHECKED);
    if (ui->displayPower) ui->displayPower->setBrightnessLevel(
        static_cast<DisplayPowerService::BrightnessLevel>(i));
    return;
  }
}

void WatchUi::timeoutEvent(lv_event_t *event) {
  WatchUi *ui = static_cast<WatchUi *>(lv_event_get_user_data(event));
  lv_obj_t *target = static_cast<lv_obj_t *>(lv_event_get_target(event));
  for (uint8_t i = 0; i < 4; ++i) if (target == ui->timeoutButtons[i]) {
    for (lv_obj_t *button : ui->timeoutButtons) lv_obj_clear_state(button, LV_STATE_CHECKED);
    lv_obj_add_state(target, LV_STATE_CHECKED);
    if (ui->displayPower) ui->displayPower->setTimeoutOption(
        static_cast<DisplayPowerService::TimeoutOption>(i));
    return;
  }
}

void WatchUi::faceEvent(lv_event_t *event) {
  WatchUi *ui = static_cast<WatchUi *>(lv_event_get_user_data(event));
  lv_obj_t *target = static_cast<lv_obj_t *>(lv_event_get_target(event));
  ui->setFace(target == ui->faceButtons[2] ? Face::EvoServer :
              target == ui->faceButtons[1] ? Face::Minimal : Face::EvoDigital);
  ui->show(Page::Clock);
}

void WatchUi::connectivityEvent(lv_event_t *event) {
  WatchUi *ui = static_cast<WatchUi *>(lv_event_get_user_data(event));
  lv_obj_t *target = static_cast<lv_obj_t *>(lv_event_get_target(event));
  if (!ui->connectivity) return;
  if (target == ui->bluetoothButton) ui->connectivity->toggleBluetooth();
  else if (target == ui->wifiButton) ui->connectivity->toggleWifi();
  else if (target == ui->pairingButton) {
    if (ui->connectivity->pairingModeActive()) ui->connectivity->cancelPairingMode();
    else ui->connectivity->startPairingMode();
  } else if (target == ui->clearBondsButton) {
    lv_obj_clear_flag(ui->bondDialog, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(ui->bondDialog);
  }
  ui->updateConnectivity();
}

void WatchUi::bondDialogEvent(lv_event_t *event) {
  WatchUi *ui = static_cast<WatchUi *>(lv_event_get_user_data(event));
  lv_obj_t *target = static_cast<lv_obj_t *>(lv_event_get_target(event));
  if (target == ui->bondDeleteButton && ui->connectivity) ui->connectivity->clearBleBonds();
  lv_obj_add_flag(ui->bondDialog, LV_OBJ_FLAG_HIDDEN);
  ui->updateConnectivity();
}

void WatchUi::updateConnectivity() {
  if (!connectivity || !bluetoothButton || !wifiButton) return;
  const RadioState ble = connectivity->bluetoothState();
  const RadioState wifi = connectivity->wifiState();
  const char *bleText = ble == RadioState::Connected ? "BLUETOOTH   CONECTADO" :
                        ble == RadioState::Ready ? "BLUETOOTH   VISIBLE" :
                        ble == RadioState::Starting ? "BLUETOOTH   INICIANDO" :
                        ble == RadioState::Error ? "BLUETOOTH   ERROR" : "BLUETOOTH   OFF";
  const char *wifiText = wifi == RadioState::Scanning ? "WI-FI   BUSCANDO" :
                         wifi == RadioState::Ready ? "WI-FI   LISTO" :
                         wifi == RadioState::Connecting ? "WI-FI   CONECTANDO" :
                         wifi == RadioState::Connected ? "WI-FI   CONECTADO" :
                         wifi == RadioState::Error ? "WI-FI   ERROR" : "WI-FI   OFF";
  lv_label_set_text(lv_obj_get_child(bluetoothButton, 0), bleText);
  lv_label_set_text(lv_obj_get_child(wifiButton, 0), wifiText);
  lv_label_set_text_fmt(radioSummary, "BT %s   WIFI %s",
                        ble == RadioState::Off ? "-" : "+",
                        wifi == RadioState::Off ? "-" : "+");
  lv_obj_set_style_bg_color(bluetoothButton, lv_color_hex(ble == RadioState::Off ? kPanel : 0x123A38), 0);
  lv_obj_set_style_bg_color(wifiButton, lv_color_hex(wifi == RadioState::Off ? kPanel : 0x122A42), 0);

  lv_label_set_text(lv_obj_get_child(pairingButton, 0),
                    connectivity->pairingModeActive() ? "CERRAR PAIRING" : "EMPAREJAR MOVIL");
  lv_obj_set_state(clearBondsButton, LV_STATE_DISABLED, connectivity->bondCount() == 0);

  if (pc && pcNameLabel && pcStateLabel && pcMetricsLabel) {
    const PcSnapshot pcData = pc->snapshot();
    lv_label_set_text(pcNameLabel, pcData.name[0] ? pcData.name : "PC PRINCIPAL");
    lv_label_set_text(pcStateLabel, pc->stateText());
    lv_obj_set_style_text_color(pcStateLabel, lv_color_hex(pcStateColor(pcData.state)), 0);
    if (pcData.state == PcState::Online && pcData.telemetryAvailable) {
      char volume[8] = "--";
      if (pcData.volumePercent >= 0)
        snprintf(volume, sizeof(volume), "%d%%", pcData.volumePercent);
      const uint32_t days = pcData.uptimeSeconds / 86400UL;
      const uint32_t hours = (pcData.uptimeSeconds % 86400UL) / 3600UL;
      char uptime[24] = {};
      if (days)
        snprintf(uptime, sizeof(uptime), "%lud %luh", static_cast<unsigned long>(days),
                 static_cast<unsigned long>(hours));
      else
        snprintf(uptime, sizeof(uptime), "%luh", static_cast<unsigned long>(hours));
      char metrics[128] = {};
      snprintf(metrics, sizeof(metrics),
               "CPU %.0f%%   RAM %.0f%%   DISCO %.0f%%\nACTIVO %s   VOLUMEN %s",
               pcData.cpuPercent, pcData.memoryPercent, pcData.diskPercent,
               uptime, volume);
      lv_label_set_text(pcMetricsLabel, metrics);
    } else {
      lv_label_set_text(pcMetricsLabel, "CPU --   RAM --   DISCO --\nACTIVO --   VOLUMEN --");
    }
    if (pcRefreshButton)
      lv_obj_set_state(pcRefreshButton, LV_STATE_DISABLED,
                       !pcData.configured || pcData.requestInProgress);
    if (lv_obj_t *detail = menuDetail(Page::Pc)) {
      if (pcData.state == PcState::Online && pcData.telemetryAvailable)
        lv_label_set_text_fmt(detail, "ONLINE  ·  CPU %.0f%%  ·  RAM %.0f%%",
                              pcData.cpuPercent, pcData.memoryPercent);
      else
        lv_label_set_text(detail, pc->stateText());
      lv_obj_set_style_text_color(detail, lv_color_hex(pcStateColor(pcData.state)), 0);
    }
  }

  char details[360];
  if (connectivity->passkeyVisible()) {
    snprintf(details, sizeof(details), "PIN: %06lu  ·  EXPIRA EN %u S",
             static_cast<unsigned long>(connectivity->pairingPasskey()),
             connectivity->pairingSecondsRemaining());
  } else if (connectivity->pairingModeActive()) {
    snprintf(details, sizeof(details), "EMPAREJAMIENTO ACTIVO  ·  %u S",
             connectivity->pairingSecondsRemaining());
  } else if (wifi == RadioState::Connected) {
    snprintf(details, sizeof(details), "%s\n%s  ·  %ld dBm",
             connectivity->connectedSsid(), connectivity->ipAddress().c_str(),
             static_cast<long>(connectivity->rssi()));
  } else {
    snprintf(details, sizeof(details), "SIN CONEXION WI-FI\n%u dispositivo%s vinculado%s",
             connectivity->bondCount(), connectivity->bondCount() == 1 ? "" : "s",
             connectivity->bondCount() == 1 ? "" : "s");
  }
  lv_label_set_text(connectionDetails, details);
  if (lv_obj_t *detail = menuDetail(Page::Connection))
    lv_label_set_text_fmt(detail, "BT %s  ·  WI-FI %s",
                          ble == RadioState::Connected ? "CONECTADO" : "LISTO",
                          wifi == RadioState::Connected ? "CONECTADO" : "OFF");
}

void WatchUi::updateServer() {
  if (!server || !serverStateLabel || !serverMessageLabel || !serverMetricValueLabels[0]) return;
  const ServerSnapshot data = server->snapshot();
  const char *state = "NO CONFIGURADO";
  uint32_t stateColor = kMuted;
  switch (data.state) {
    case ServerState::NoWifi: state = "SIN WI-FI"; stateColor = 0xFFB454; break;
    case ServerState::Connecting: state = "CONECTANDO"; stateColor = kAccentBlue; break;
    case ServerState::Updating: state = "ACTUALIZANDO"; stateColor = kAccentBlue; break;
    case ServerState::Online: state = "ONLINE"; stateColor = kAccent; break;
    case ServerState::Offline: state = "OFFLINE"; stateColor = 0xFF8797; break;
    case ServerState::Error: state = "ERROR"; stateColor = 0xFF5D73; break;
    case ServerState::Stale: state = "DATOS ANTIGUOS"; stateColor = 0xFFB454; break;
    default: break;
  }
  if (data.controlState == ServerControlState::Sending) {
    state = "ENVIANDO"; stateColor = kAccentBlue;
  } else if (data.controlState == ServerControlState::Rebooting) {
    state = "REINICIANDO..."; stateColor = 0xFFD18A;
  } else if (data.controlState == ServerControlState::ShuttingDown) {
    state = "APAGANDO..."; stateColor = 0xFF8797;
  }
  lv_label_set_text_fmt(serverStateLabel, "SERVER  %s", state);
  if (lv_obj_t *detail = menuDetail(Page::Server)) {
    const bool attention = data.stats.available && strcmp(data.stats.health, "attention") == 0;
    if (data.state == ServerState::Online && data.stats.available) {
      lv_label_set_text_fmt(detail, "%s  ·  CPU %.0f%%  ·  RAM %.0f%%",
                            attention ? "ATENCION" : "ONLINE",
                            data.stats.cpuPercent, data.stats.memoryPercent);
      lv_obj_set_style_text_color(detail, lv_color_hex(attention ? 0xFFB454 : kAccent), 0);
    } else {
      lv_label_set_text(detail, state);
      lv_obj_set_style_text_color(detail, lv_color_hex(stateColor), 0);
    }
  }
  lv_obj_set_style_text_color(serverStateLabel, lv_color_hex(stateColor), 0);
  const char *message = server->errorText();
  if (!message[0]) message = data.configured ? "Preparado" : "Servidor no configurado";
  lv_label_set_text(serverMessageLabel, message);
  lv_obj_set_state(serverRefreshButton, LV_STATE_DISABLED,
                   data.requestInProgress || !data.configured);
  for (lv_obj_t *button : serverControlButtons)
    lv_obj_set_state(button, LV_STATE_DISABLED,
                     data.requestInProgress || !data.configured || !data.controlConfigured);
  if (!data.stats.available || data.stats.metricCount == 0) {
    for (lv_obj_t *value : serverMetricValueLabels) lv_label_set_text(value, "--");
    lv_label_set_text(serverUpdatedLabel, "Sin datos recientes");
    return;
  }
  char metricText[32];
  snprintf(metricText, sizeof(metricText), "%.0f %%  %s", data.stats.cpuPercent,
           trendText(data.stats.cpuTrend));
  lv_label_set_text(serverMetricValueLabels[0], metricText);
  if (data.stats.temperatureAvailable) {
    snprintf(metricText, sizeof(metricText), "%.0f \xC2\xB0" "C  %s", data.stats.temperatureC,
             trendText(data.stats.temperatureTrend));
    lv_label_set_text(serverMetricValueLabels[1], metricText);
  } else lv_label_set_text(serverMetricValueLabels[1], "-- \xC2\xB0" "C");
  snprintf(metricText, sizeof(metricText), "%.0f %%  %s", data.stats.memoryPercent,
           trendText(data.stats.memoryTrend));
  lv_label_set_text(serverMetricValueLabels[2], metricText);
  snprintf(metricText, sizeof(metricText), "%.0f %%", data.stats.diskPercent);
  lv_label_set_text(serverMetricValueLabels[3], metricText);
  char uptime[32] = "--";
  if (data.stats.uptimeAvailable) {
    const uint32_t days = data.stats.uptimeSeconds / 86400UL;
    const uint32_t hours = (data.stats.uptimeSeconds % 86400UL) / 3600UL;
    snprintf(uptime, sizeof(uptime), "%lu d %lu h", static_cast<unsigned long>(days),
             static_cast<unsigned long>(hours));
  }
  if (serverFaceStateLabel) {
    lv_label_set_text_fmt(serverFaceStateLabel, "SERVER  %s",
                          data.state == ServerState::Online ? "ONLINE" :
                          data.state == ServerState::Stale ? "ANTIGUO" : "--");
    snprintf(metricText, sizeof(metricText), "%.0f %% %s", data.stats.cpuPercent,
             trendText(data.stats.cpuTrend));
    lv_label_set_text(serverFaceValueLabels[0], metricText);
    if (data.stats.temperatureAvailable) {
      snprintf(metricText, sizeof(metricText), "%.0f \xC2\xB0" "C %s", data.stats.temperatureC,
               trendText(data.stats.temperatureTrend));
      lv_label_set_text(serverFaceValueLabels[1], metricText);
    } else lv_label_set_text(serverFaceValueLabels[1], "-- \xC2\xB0" "C");
    snprintf(metricText, sizeof(metricText), "%.0f %% %s", data.stats.memoryPercent,
             trendText(data.stats.memoryTrend));
    lv_label_set_text(serverFaceValueLabels[2], metricText);
    snprintf(metricText, sizeof(metricText), "%.0f %%", data.stats.diskPercent);
    lv_label_set_text(serverFaceValueLabels[3], metricText);
  }
  const uint32_t ageMinutes = (millis() - data.stats.updatedAt) / 60000UL;
  lv_label_set_text_fmt(serverUpdatedLabel, "Uptime %s  ·  hace %lu min", uptime,
                        static_cast<unsigned long>(ageMinutes));
}

void WatchUi::applyFace(Face face) {
  USBSerial.println("APPLY_FACE_STEP 1 FLAGS");
  currentFace = face;
  const bool minimal = face == Face::Minimal;
  const bool serverFace = face == Face::EvoServer;
  lv_obj_set_flag(timeLabel, LV_OBJ_FLAG_HIDDEN, !serverFace);
  lv_obj_set_flag(largeTimeLabel, LV_OBJ_FLAG_HIDDEN, serverFace);
  lv_obj_set_flag(secondsLabel, LV_OBJ_FLAG_HIDDEN, minimal || serverFace);
  lv_obj_set_flag(radioSummary, LV_OBJ_FLAG_HIDDEN, minimal);
  lv_obj_set_flag(timeFrame, LV_OBJ_FLAG_HIDDEN, minimal || serverFace);
  lv_obj_set_flag(dateCaption, LV_OBJ_FLAG_HIDDEN, minimal || serverFace);
  lv_obj_set_flag(accentLine, LV_OBJ_FLAG_HIDDEN, minimal || serverFace);
  lv_obj_set_flag(weekdayLabel, LV_OBJ_FLAG_HIDDEN, minimal || serverFace);
  lv_obj_set_flag(dateCard, LV_OBJ_FLAG_HIDDEN, serverFace);
  USBSerial.println("APPLY_FACE_STEP 2 SERVER_OBJECTS");
  lv_obj_set_flag(serverFaceStateLabel, LV_OBJ_FLAG_HIDDEN, !serverFace);
  for (lv_obj_t *card : serverFaceCards) lv_obj_set_flag(card, LV_OBJ_FLAG_HIDDEN, !serverFace);
  USBSerial.println("APPLY_FACE_STEP 3 DATE_STYLE");
  lv_obj_set_style_bg_opa(dateCard, minimal ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(dateCard, minimal ? 0 : 1, 0);
  lv_obj_set_size(dateCard, minimal ? 330 : 334, minimal ? 42 : 64);
  lv_obj_align(dateCard, LV_ALIGN_TOP_MID, 0, minimal ? 300 : 294);
  lv_obj_set_width(dateLabel, minimal ? 330 : 220);
  lv_obj_set_style_text_align(dateLabel, minimal ? LV_TEXT_ALIGN_CENTER : LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_align(dateLabel, minimal ? LV_ALIGN_CENTER : LV_ALIGN_RIGHT_MID, minimal ? 0 : -18, 0);
  lv_obj_align(largeTimeLabel, LV_ALIGN_TOP_MID, 0, minimal ? 176 : 124);
  USBSerial.println("APPLY_FACE_STEP 4 BRAND");
  lv_label_set_text(brandLabel, serverFace ? "EVO SERVER" : "EVO WATCH");
  USBSerial.println("APPLY_FACE_STEP 5 FACE_BUTTONS");
  for (uint8_t i = 0; i < 3; ++i) {
    USBSerial.printf("APPLY_FACE_BUTTON %u STATE_BEGIN\n", i);
    const bool selected = i == static_cast<uint8_t>(face);
    lv_obj_set_state(faceButtons[i], LV_STATE_CHECKED, selected);
    USBSerial.printf("APPLY_FACE_BUTTON %u STATE_END\n", i);
    const char *name = i == 0 ? "EVO DIGITAL" : i == 1 ? "MINIMAL" : "EVO SERVER";
    USBSerial.printf("APPLY_FACE_BUTTON %u TEXT_BEGIN\n", i);
    lv_label_set_text_fmt(lv_obj_get_child(faceButtons[i], 0), selected ? "%s\nACTUAL" : "%s", name);
    USBSerial.printf("APPLY_FACE_BUTTON %u TEXT_END\n", i);
  }
  USBSerial.println("APPLY_FACE_STEP 6 DONE");
}

bool WatchUi::setFace(Face face) {
  if (face != Face::EvoDigital && face != Face::Minimal && face != Face::EvoServer) return false;
  applyFace(face);
  if (displayPower) displayPower->setWatchFaceOption(static_cast<uint8_t>(face));
  return true;
}

const char *WatchUi::faceId() const {
  return currentFace == Face::EvoServer ? "EVO_SERVER" :
         currentFace == Face::Minimal ? "MINIMAL" : "EVO_DIGITAL";
}

void WatchUi::update(const WatchDateTime &time, const BatteryState &battery, bool renderUi) {
  char text[280];
  if (renderUi && time.valid) {
    snprintf(text, sizeof(text), "%02u:%02u", time.hour, time.minute);
    lv_label_set_text(timeLabel, text);
    lv_label_set_text(largeTimeLabel, text);
    snprintf(text, sizeof(text), "%02u", time.second); lv_label_set_text(secondsLabel, text);
    lv_label_set_text(weekdayLabel, kWeekdays[time.weekday]);
    snprintf(text, sizeof(text), "%u %s", time.day, kMonths[time.month]); lv_label_set_text(dateLabel, text);
  } else if (renderUi) {
    lv_label_set_text(timeLabel, "--:--");
    lv_label_set_text(largeTimeLabel, "--:--");
    lv_label_set_text(secondsLabel, "--");
    lv_label_set_text(weekdayLabel, "RTC NO DISPONIBLE"); lv_label_set_text(dateLabel, "REVISAR FECHA Y HORA");
  }
  if (renderUi && battery.available && battery.connected) {
    snprintf(text, sizeof(text), "%s%u%%", battery.charging ? "+" : "", battery.percent);
    const int fillWidth = 2 + (battery.percent * 24) / 100;
    lv_obj_set_width(batteryFill, fillWidth);
    lv_obj_set_style_bg_color(batteryFill,
                              lv_color_hex(battery.percent <= 15 ? 0xFF5D73 :
                                           battery.percent <= 35 ? 0xFFB454 : kAccent), 0);
  } else if (renderUi) {
    snprintf(text, sizeof(text), "--%%");
    lv_obj_set_width(batteryFill, 2);
    lv_obj_set_style_bg_color(batteryFill, lv_color_hex(kMuted), 0);
  }
  if (renderUi) lv_label_set_text(batteryLabel, text);
  if (renderUi) {
    lv_obj_t *detail = menuDetail(Page::System);
    if (detail && battery.available && battery.connected)
      lv_label_set_text_fmt(detail, "BATERIA %u%%  ·  EVO %s", battery.percent, EvoFirmware::kVersion);
    else if (detail)
      lv_label_set_text_fmt(detail, "EVO %s", EvoFirmware::kVersion);
  }
  if (renderUi && menuDetail(Page::Timer)) {
    lv_obj_t *detail = menuDetail(Page::Timer);
    if (timerFinished) lv_label_set_text(detail, "FINALIZADO  ·  TOCA PARA ABRIR");
    else if (!timerActive) lv_label_set_text(detail, "Cuenta atras");
  }
  if (timerActive) {
    const int32_t remainingMs = static_cast<int32_t>(timerDeadline - millis());
    if (remainingMs <= 0) {
      timerActive = false;
      timerFinished = true;
      if (renderUi) {
        lv_label_set_text(timerValueLabel, "FINALIZADO");
        if (lv_obj_t *detail = menuDetail(Page::Timer))
          lv_label_set_text(detail, "FINALIZADO  ·  TOCA PARA ABRIR");
      }
      if (displayPower) displayPower->registerActivity();
      show(Page::Timer);
    } else {
      const uint32_t remainingSeconds = (static_cast<uint32_t>(remainingMs) + 999UL) / 1000UL;
      snprintf(text, sizeof(text), "%02lu:%02lu", static_cast<unsigned long>(remainingSeconds / 60UL),
               static_cast<unsigned long>(remainingSeconds % 60UL));
      if (renderUi) {
        lv_label_set_text(timerValueLabel, text);
        if (lv_obj_t *detail = menuDetail(Page::Timer))
          lv_label_set_text_fmt(detail, "EN CURSO  ·  %s", text);
      }
    }
  }
  if (renderUi && stopwatchValueLabel && (stopwatchRunning || stopwatchElapsedMs > 0)) {
    const uint32_t elapsedMs = stopwatchElapsedMs +
        (stopwatchRunning ? millis() - stopwatchStartedAt : 0);
    const uint32_t elapsedSeconds = elapsedMs / 1000UL;
    snprintf(text, sizeof(text), "%02lu:%02lu", static_cast<unsigned long>(elapsedSeconds / 60UL),
             static_cast<unsigned long>(elapsedSeconds % 60UL));
    lv_label_set_text(stopwatchValueLabel, text);
    if (lv_obj_t *detail = menuDetail(Page::Stopwatch))
      lv_label_set_text_fmt(detail, "%s  ·  %s", stopwatchRunning ? "EN MARCHA" : "PAUSADO", text);
  } else if (renderUi) {
    if (lv_obj_t *detail = menuDetail(Page::Stopwatch)) lv_label_set_text(detail, "Tiempo transcurrido");
  }
  if (renderUi && systemDetails) {
    const uint64_t uptimeSeconds = esp_timer_get_time() / 1000000ULL;
    const uint32_t days = uptimeSeconds / 86400UL;
    const uint32_t hours = (uptimeSeconds % 86400UL) / 3600UL;
    const uint32_t minutes = (uptimeSeconds % 3600UL) / 60UL;
    char batteryValue[24] = "No disponible";
    char batteryDetail[32] = "";
    if (battery.available && battery.connected) {
      snprintf(batteryValue, sizeof(batteryValue), "%u %%", battery.percent);
      snprintf(batteryDetail, sizeof(batteryDetail), "%u mV  ·  %s", battery.millivolts,
               battery.charging ? "Cargando" : "En bateria");
    }
    snprintf(text, sizeof(text),
             "EVO WATCH  %s\nESP32-S3\n\nBATERIA\n%s\n%s\n\nTIEMPO ACTIVO\n%lu d  %lu h  %lu min\n\nMEMORIA LIBRE\nHeap %lu KB  ·  PSRAM %lu KB",
             EvoFirmware::kVersion, batteryValue, batteryDetail,
             static_cast<unsigned long>(days), static_cast<unsigned long>(hours),
             static_cast<unsigned long>(minutes), static_cast<unsigned long>(ESP.getFreeHeap() / 1024UL),
             static_cast<unsigned long>(ESP.getFreePsram() / 1024UL));
    lv_label_set_text(systemDetails, text);
  }
}
