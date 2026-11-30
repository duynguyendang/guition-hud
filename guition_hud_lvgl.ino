#include <Arduino_GFX_Library.h>
#include <lvgl.h>
#include <ChronosESP32.h>
#include <Wire.h>
#include <TAMC_GT911.h>

// --- 1. HARDWARE CONFIG ---
#define TFT_BL 1
#define TOUCH_SDA 19
#define TOUCH_SCL 20
#define TOUCH_RST 38
#define CANVAS_W 200
#define CANVAS_H 220
#define MAX_HISTORY 10
#define ICON_RES 48
#define ICON_DISP 144  // icon size on screen (48 * 3). Rendered 1:1 in dest pixels.
#define STATUS_H 28    // UI P0: top status bar height (always visible)

// --- 2. MESSAGE ---
struct MsgData {
    char appName[32];
    char title[64];
    char body[256];
};
MsgData msgHistory[MAX_HISTORY];
int msgHead = 0, msgCount = 0, viewIndex = 0;
lv_color_t *cbuf = NULL;

// --- 3. INIT ---
Arduino_DataBus *bus = new Arduino_ESP32QSPI(45, 47, 21, 48, 40, 39);
Arduino_GFX *gfx = new Arduino_NV3041A(bus, GFX_NOT_DEFINED, 0, true, 480, 272);
TAMC_GT911 ts = TAMC_GT911(TOUCH_SDA, TOUCH_SCL, -1, TOUCH_RST, 480, 272);
ChronosESP32 chronos("CHRONOS_HUD_V6");

// UI Objects
// UI P0: ui_clock / ui_speed / ui_eta / ui_phone_bat / ui_bt_icon removed.
// They overlapped the arrow (speed at 15,15 sat on the icon), vanished
// while navigating (clock), or sat on top of the message panel (battery).
// Replaced by a top status bar + street + combined ETA/speed labels.
lv_obj_t * ui_nav_panel, * ui_canvas_arrow, * ui_dist, * ui_street, * ui_eta_speed;
lv_obj_t * ui_msg_panel, * ui_msg_title, * ui_msg_body, * ui_msg_page;
lv_obj_t * ui_status_bar, * ui_status_time, * ui_status_right;
lv_obj_t * ui_splash_screen, * ui_main_screen;
lv_obj_t * ui_btn_prev, * ui_btn_next;

// States
uint32_t last_icon_crc = 0xFFFFFFFF;
unsigned long last_nav_update = 0;
const unsigned long NAV_TIMEOUT = 10000;
bool is_urgent_turn = false;
bool bleConnected = false;   // UI P0: drives the disconnect banner + nav dimming
bool newMsgPending = false;  // UI P0: a message arrived while reading an older one

LV_FONT_DECLARE(font_vi_20);
LV_FONT_DECLARE(font_vi_18);

// --- 4. FUNCTIONS ---

void updateMsgUI() {
    // UI P0: empty state is a message, not a blank panel.
    if (msgCount == 0) {
        lv_label_set_text(ui_msg_title, "Thông báo");
        lv_label_set_text(ui_msg_body, "Chưa có thông báo");
        lv_label_set_text(ui_msg_page, "");
        return;
    }
    int realIdx = (msgHead - 1 - viewIndex + MAX_HISTORY) % MAX_HISTORY;
    lv_label_set_text(ui_msg_title, msgHistory[realIdx].appName);
    String fullContent = String(msgHistory[realIdx].title) + "\n" + String(msgHistory[realIdx].body);
    lv_label_set_text(ui_msg_body, fullContent.c_str());
    if (newMsgPending && viewIndex != 0)
        lv_label_set_text_fmt(ui_msg_page, "%d/%d • mới", viewIndex + 1, msgCount);
    else
        lv_label_set_text_fmt(ui_msg_page, "%d/%d", viewIndex + 1, msgCount);
}

// UI P0: connection state is a banner, not a tiny "DIS" in the corner.
// Red status bar + dimmed nav panel = "the arrow may be stale".
void setConnected(bool c) {
    bleConnected = c;
    lv_obj_set_style_bg_color(ui_status_bar,
        c ? lv_color_hex(0x111111) : lv_color_hex(0x7A1F1F), 0);
    lv_obj_set_style_opa(ui_nav_panel, c ? LV_OPA_COVER : LV_OPA_50, 0);
    if (!c) lv_label_set_text(ui_status_right, "BT ✗ Mất kết nối");
}

void updateStatusRight() {
    if (!bleConnected) return;  // setConnected() owns the disconnected text
    lv_label_set_text_fmt(ui_status_right, "BT ✓ %d%%", chronos.getPhoneBattery());
}

// --- Icon rendering (FIX 2026-11-30) ---
// Old drawNeonIcon() expanded every 48x48 source pixel into a solid 3x3
// block, so every diagonal edge was a staircase. The source is 1-bit, so
// there is no grey to interpolate from — the grey must be SYNTHESISED by
// sampling the source at fractional coordinates (bilinear on 0/255) and
// blending white core -> coloured glow -> black. The arrow itself is still
// Google's bitmap, so the direction stays correct by definition; only the
// rendering is smoothed. Runs only when iconCRC changes, never per frame.
static inline bool iconBit(const uint8_t* bitmap, int x, int y) {
    if (x < 0) x = 0; if (x >= ICON_RES) x = ICON_RES - 1;
    if (y < 0) y = 0; if (y >= ICON_RES) y = ICON_RES - 1;
    int idx = y * ICON_RES + x;
    return (bitmap[idx / 8] >> (7 - (idx % 8))) & 0x01;
}

// Bilinear sample of the 1-bit source at fractional source coords.
// Returns 0..255 coverage. Edge pixels get intermediate values -> smooth edge.
static uint8_t sampleIconAlpha(const uint8_t* bitmap, float fx, float fy) {
    if (fx < 0) fx = 0; if (fx > ICON_RES - 1) fx = ICON_RES - 1;
    if (fy < 0) fy = 0; if (fy > ICON_RES - 1) fy = ICON_RES - 1;
    int x0 = (int)fx, y0 = (int)fy;
    int x1 = x0 + 1; if (x1 >= ICON_RES) x1 = ICON_RES - 1;
    int y1 = y0 + 1; if (y1 >= ICON_RES) y1 = ICON_RES - 1;
    float tx = fx - x0, ty = fy - y0;
    float a00 = iconBit(bitmap, x0, y0) ? 255.0f : 0.0f;
    float a10 = iconBit(bitmap, x1, y0) ? 255.0f : 0.0f;
    float a01 = iconBit(bitmap, x0, y1) ? 255.0f : 0.0f;
    float a11 = iconBit(bitmap, x1, y1) ? 255.0f : 0.0f;
    float a = (a00 * (1 - tx) + a10 * tx) * (1 - ty)
            + (a01 * (1 - tx) + a11 * tx) * ty;
    return (uint8_t)a;
}

void drawNeonIcon(const uint8_t* bitmap, lv_color_t color) {
    if (cbuf == NULL || bitmap == NULL) return;

    memset(cbuf, 0, CANVAS_W * CANVAS_H * sizeof(lv_color_t));

    const float scale = (float)ICON_DISP / (float)ICON_RES;  // 3.0
    int offset_x = (CANVAS_W - ICON_DISP) / 2;
    int offset_y = 10;  // UI P0: was 15; 10 leaves room for street + ETA rows below

    for (int dy = 0; dy < ICON_DISP; dy++) {
        for (int dx = 0; dx < ICON_DISP; dx++) {
            // Source coordinate of this dest pixel centre.
            float fx = (dx + 0.5f) / scale - 0.5f;
            float fy = (dy + 0.5f) / scale - 0.5f;
            uint8_t a = sampleIconAlpha(bitmap, fx, fy);

            // Glow: average coverage ~4 dest px away in 4 directions.
            // This is a halo OUTSIDE the shape, not a 3x3 block under it.
            // (Old code drew glow at +-1 dest px, then overwrote it with the
            // 3x3 white core, so there was effectively no glow at all.)
            float g = (sampleIconAlpha(bitmap, fx - 4.0f / scale, fy)
                     + sampleIconAlpha(bitmap, fx + 4.0f / scale, fy)
                     + sampleIconAlpha(bitmap, fx, fy - 4.0f / scale)
                     + sampleIconAlpha(bitmap, fx, fy + 4.0f / scale)) * 0.25f;

            int px = offset_x + dx;
            int py = offset_y + dy;
            if (px < 0 || px >= CANVAS_W || py < 0 || py >= CANVAS_H) continue;

            lv_color_t out = lv_color_black();
            if (g > 0) {
                // Glow at most ~45% theme colour.
                out = lv_color_mix(color, out, (uint8_t)(g * 0.45f));
            }
            if (a > 0) {
                // White core, blended by coverage so edges are grey, not stepped.
                out = lv_color_mix(lv_color_white(), out, a);
            }
            cbuf[py * CANVAS_W + px] = out;
        }
    }

    lv_obj_invalidate(ui_canvas_arrow);
}

// Parse "500 m", "50 m", "1.2 km", "1,2 km" -> metres. -1 if unknown.
// Old code: km always returned 1000, so a 1.2 km turn looked like 1000 m
// and a 12 km turn looked identical; gold/urgent thresholds never fired
// correctly for km distances.
float parseDistanceMeters(const String& dStr) {
    String s = dStr;
    s.trim();
    if (s.length() == 0) return -1;
    s.replace(",", ".");
    bool isKm = s.indexOf("km") >= 0;
    // Keep only digits and '.' before the unit.
    String num = "";
    for (unsigned int i = 0; i < s.length(); i++) {
        char c = s[i];
        if ((c >= '0' && c <= '9') || c == '.') num += c;
        else if (num.length() > 0) break;
    }
    if (num.length() == 0) return -1;
    float v = num.toFloat();
    return isKm ? v * 1000.0f : v;
}

// UI P0: nav panel layout (panel is 200x244, y 28..272).
// Icon ends at panel y 154 (canvas y 0 + offset 10 + 144).
// Distance 48pt at y 159..207, street 18pt at y 207..225,
// ETA+speed 18pt at y 225..243. No label overlaps another.
void updateHUD() {
    Navigation nav = chronos.getNavigation();
    if (nav.active) {
        last_nav_update = millis();
        lv_obj_clear_flag(ui_nav_panel, LV_OBJ_FLAG_HIDDEN);

        float m = parseDistanceMeters(nav.distance);
        lv_color_t theme = (m >= 0 && m < 200) ? lv_color_hex(0xFFD700) : lv_color_hex(0x00BFFF);
        is_urgent_turn = (m >= 0 && m < 50);

        if (nav.hasIcon && nav.iconCRC != last_icon_crc) {
            drawNeonIcon(nav.icon, theme);
            last_icon_crc = nav.iconCRC;
        }

        lv_label_set_text(ui_dist, nav.distance.c_str());
        lv_obj_set_style_text_color(ui_dist, theme, 0);

        // UI P0: street name belongs in the nav panel, not only in the
        // message history. Show the first clause of the instruction
        // ("Rẽ trái vào Nguyễn Trãi"), dot-truncated to the panel width.
        String street = nav.directions;
        int comma = street.indexOf(",");
        if (comma > 0) street = street.substring(0, comma);
        if (street.length() > 28) street = street.substring(0, 28);
        lv_label_set_text(ui_street, street.c_str());

        // UI P0: ETA + speed share one row (white, never gold — gold is
        // reserved for "about to turn" on the distance label).
        String speedVal = nav.speed;
        if (speedVal == "" || speedVal == "null") speedVal = "0";
        if (nav.eta != "" && nav.duration != "")
            lv_label_set_text_fmt(ui_eta_speed, "%s · %s · %s km/h",
                nav.eta.c_str(), nav.duration.c_str(), speedVal.c_str());
        else
            lv_label_set_text_fmt(ui_eta_speed, "%s km/h", speedVal.c_str());

        static String last_guide = "";
        if (nav.directions != last_guide && nav.directions.length() > 0) {
            if (nav.directions.length() >= 256) {
                Serial.println("WARNING: Navigation message body truncated");
            }
            snprintf(msgHistory[msgHead].appName, 32, "MAPS");
            snprintf(msgHistory[msgHead].title, 64, "Dẫn đường");
            snprintf(msgHistory[msgHead].body, 256, "%s", nav.directions.c_str());
            msgHead = (msgHead + 1) % MAX_HISTORY;
            if (msgCount < MAX_HISTORY) msgCount++;
            viewIndex = 0; last_guide = nav.directions; updateMsgUI();
        }
    } else if (millis() - last_nav_update > NAV_TIMEOUT) {
        lv_obj_add_flag(ui_nav_panel, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(ui_street, "");
        lv_label_set_text(ui_eta_speed, "");
        // FIX: forget the old icon so the next navigation redraws it
        // instead of keeping a stale arrow on screen.
        last_icon_crc = 0xFFFFFFFF;
        is_urgent_turn = false;
    }
}

// --- 5. UI ---
static void onMsgNavBtn(lv_event_t * e) {
    // UI P0: real buttons, not swipe-only. "<" = older, ">" = newer.
    bool older = (bool)lv_event_get_user_data(e);
    if (older) {
        if (viewIndex < msgCount - 1) { viewIndex++; updateMsgUI(); }
    } else {
        if (viewIndex > 0) { viewIndex--; if (viewIndex == 0) newMsgPending = false; updateMsgUI(); }
    }
}

void setupMainUI() {
    ui_main_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(ui_main_screen, lv_color_hex(0x000000), 0);

    // UI P0: top status bar, always visible — time left, BT + battery right.
    // Replaces the big clock (which vanished while navigating) and the
    // battery label (which sat on top of the message panel at y -5).
    ui_status_bar = lv_obj_create(ui_main_screen);
    lv_obj_set_size(ui_status_bar, 480, STATUS_H);
    lv_obj_align(ui_status_bar, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(ui_status_bar, lv_color_hex(0x7A1F1F), 0);  // red until first connect
    lv_obj_set_style_border_width(ui_status_bar, 0, 0);
    lv_obj_set_style_radius(ui_status_bar, 0, 0);
    lv_obj_set_style_pad_all(ui_status_bar, 0, 0);

    ui_status_time = lv_label_create(ui_status_bar);
    lv_obj_set_style_text_font(ui_status_time, &font_vi_20, 0);
    lv_obj_set_style_text_color(ui_status_time, lv_color_hex(0xFFFFFF), 0);
    lv_label_set_text(ui_status_time, "--:--");
    lv_obj_align(ui_status_time, LV_ALIGN_LEFT_MID, 10, 0);

    ui_status_right = lv_label_create(ui_status_bar);
    lv_obj_set_style_text_font(ui_status_right, &font_vi_18, 0);
    lv_obj_set_style_text_color(ui_status_right, lv_color_hex(0xFFFFFF), 0);
    lv_label_set_text(ui_status_right, "BT ✗ Mất kết nối");
    lv_obj_align(ui_status_right, LV_ALIGN_RIGHT_MID, -10, 0);

    // Panel Nav (200 x 244, below the status bar)
    ui_nav_panel = lv_obj_create(ui_main_screen);
    lv_obj_set_size(ui_nav_panel, 200, 272 - STATUS_H);
    lv_obj_align(ui_nav_panel, LV_ALIGN_TOP_LEFT, 0, STATUS_H);
    lv_obj_set_style_bg_color(ui_nav_panel, lv_color_hex(0x000000), 0);
    lv_obj_set_style_border_width(ui_nav_panel, 0, 0);
    lv_obj_set_style_pad_all(ui_nav_panel, 0, 0);

    ui_canvas_arrow = lv_canvas_create(ui_nav_panel);
    lv_canvas_set_buffer(ui_canvas_arrow, cbuf, CANVAS_W, CANVAS_H, LV_IMG_CF_TRUE_COLOR);
    lv_obj_align(ui_canvas_arrow, LV_ALIGN_TOP_MID, 0, 0);

    ui_dist = lv_label_create(ui_nav_panel);
    lv_obj_set_style_text_font(ui_dist, &lv_font_montserrat_48, 0);
    lv_obj_align(ui_dist, LV_ALIGN_BOTTOM_MID, 0, -37);

    ui_street = lv_label_create(ui_nav_panel);
    lv_obj_set_width(ui_street, 196);
    lv_label_set_long_mode(ui_street, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(ui_street, &font_vi_18, 0);
    lv_obj_set_style_text_color(ui_street, lv_color_hex(0xFFFFFF), 0);
    lv_label_set_text_align(ui_street, LV_TEXT_ALIGN_CENTER);
    lv_obj_align(ui_street, LV_ALIGN_BOTTOM_MID, 0, -19);

    ui_eta_speed = lv_label_create(ui_nav_panel);
    lv_obj_set_width(ui_eta_speed, 196);
    lv_label_set_long_mode(ui_eta_speed, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(ui_eta_speed, &font_vi_18, 0);
    lv_obj_set_style_text_color(ui_eta_speed, lv_color_hex(0xAAAAAA), 0);
    lv_label_set_text_align(ui_eta_speed, LV_TEXT_ALIGN_CENTER);
    lv_obj_align(ui_eta_speed, LV_ALIGN_BOTTOM_MID, 0, -1);

    // Panel Message (270 x 244, below the status bar)
    ui_msg_panel = lv_obj_create(ui_main_screen);
    lv_obj_set_size(ui_msg_panel, 270, 272 - STATUS_H);
    lv_obj_align(ui_msg_panel, LV_ALIGN_TOP_RIGHT, -5, STATUS_H);
    lv_obj_set_style_bg_color(ui_msg_panel, lv_color_hex(0x1A1F25), 0);
    lv_obj_set_style_radius(ui_msg_panel, 12, 0);
    lv_obj_add_event_cb(ui_msg_panel, [](lv_event_t * e){
        if(lv_event_get_code(e) == LV_EVENT_GESTURE) {
            lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_get_act());
            if (dir == LV_DIR_LEFT && viewIndex < msgCount - 1) { viewIndex++; updateMsgUI(); }
            else if (dir == LV_DIR_RIGHT && viewIndex > 0) { viewIndex--; if (viewIndex == 0) newMsgPending = false; updateMsgUI(); }
        }
    }, LV_EVENT_GESTURE, NULL);

    ui_msg_title = lv_label_create(ui_msg_panel);
    lv_obj_set_style_text_font(ui_msg_title, &font_vi_20, 0);
    lv_obj_set_style_text_color(ui_msg_title, lv_color_hex(0xFFFFFF), 0);  // UI P0: gold reserved for urgent
    lv_obj_align(ui_msg_title, LV_ALIGN_TOP_LEFT, 15, 15);

    ui_msg_body = lv_label_create(ui_msg_panel);
    lv_obj_set_width(ui_msg_body, 240);
    lv_label_set_long_mode(ui_msg_body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(ui_msg_body, &font_vi_18, 0);
    lv_obj_set_style_text_color(ui_msg_body, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(ui_msg_body, LV_ALIGN_TOP_LEFT, 15, 50);

    ui_msg_page = lv_label_create(ui_msg_panel);
    lv_obj_align(ui_msg_page, LV_ALIGN_BOTTOM_MID, 0, -22);

    // UI P0: prev/next buttons, 44x44 touch targets. Swipe still works.
    ui_btn_prev = lv_btn_create(ui_msg_panel);
    lv_obj_set_size(ui_btn_prev, 44, 44);
    lv_obj_align(ui_btn_prev, LV_ALIGN_BOTTOM_LEFT, 10, -8);
    lv_obj_add_event_cb(ui_btn_prev, onMsgNavBtn, LV_EVENT_CLICKED, (void*)true);
    lv_obj_t * lbl_prev = lv_label_create(ui_btn_prev);
    lv_label_set_text(lbl_prev, "<");
    lv_obj_center(lbl_prev);

    ui_btn_next = lv_btn_create(ui_msg_panel);
    lv_obj_set_size(ui_btn_next, 44, 44);
    lv_obj_align(ui_btn_next, LV_ALIGN_BOTTOM_RIGHT, -10, -8);
    lv_obj_add_event_cb(ui_btn_next, onMsgNavBtn, LV_EVENT_CLICKED, (void*)false);
    lv_obj_t * lbl_next = lv_label_create(ui_btn_next);
    lv_label_set_text(lbl_next, ">");
    lv_obj_center(lbl_next);

    updateMsgUI();  // UI P0: show "Chưa có thông báo" instead of a blank panel
}

// --- 6. SPLASH SCREEN ---
void setupSplash() {
    ui_splash_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(ui_splash_screen, lv_color_hex(0x000000), 0);

    lv_obj_t * logo = lv_label_create(ui_splash_screen);
    lv_label_set_text(logo, "CHRONOS HUD");
    lv_obj_set_style_text_font(logo, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(logo, lv_color_hex(0x00BFFF), 0);
    lv_obj_align(logo, LV_ALIGN_CENTER, 0, -10);

    // UI P0 (small): splash says what it is waiting for, instead of 4 words.
    lv_obj_t * sub = lv_label_create(ui_splash_screen);
    lv_label_set_text(sub, "Đang chờ điện thoại…  v1.1");
    lv_obj_set_style_text_font(sub, &font_vi_18, 0);
    lv_obj_set_style_text_color(sub, lv_color_hex(0xAAAAAA), 0);
    lv_obj_align(sub, LV_ALIGN_CENTER, 0, 35);

    lv_scr_load(ui_splash_screen);
}

// --- 7. CALLBACKS ---
void onNotification(Notification n) {
    String tempApp = n.app; tempApp.toUpperCase();
    if (tempApp.length() >= 32) {
        Serial.println("WARNING: App name truncated");
    }
    if (n.title.length() >= 64) {
        Serial.println("WARNING: Title truncated");
    }
    if (n.message.length() >= 256) {
        Serial.println("WARNING: Message body truncated");
    }
    snprintf(msgHistory[msgHead].appName, 32, "%s", tempApp.c_str());
    snprintf(msgHistory[msgHead].title, 64, "%s", n.title.c_str());
    snprintf(msgHistory[msgHead].body, 256, "%s", n.message.c_str());
    msgHead = (msgHead + 1) % MAX_HISTORY;
    if (msgCount < MAX_HISTORY) msgCount++;
    // UI P0: a new message must not yank the screen away from the message
    // the user is reading. Only jump to newest if already at newest.
    if (viewIndex == 0) {
        updateMsgUI();
    } else {
        newMsgPending = true;
        updateMsgUI();  // refreshes the "• mới" marker on the page label
    }
}

// --- 8. LOOP & SETUP ---
void loop() {
    lv_timer_handler();
    chronos.loop();
    if (lv_scr_act() == ui_main_screen) {
        updateHUD();
        static uint32_t t_status = 0;
        if (millis() - t_status > 1000) {
            lv_label_set_text(ui_status_time, chronos.getTime("%H:%M").c_str());
            t_status = millis();
        }
        static uint32_t t_bat = 0;
        if (millis() - t_bat > 5000) {
            updateStatusRight();
            t_bat = millis();
        }
        // FIX (urgent blink): old code hid the WHOLE arrow canvas every
        // 400 ms, so the arrow itself flickered/disappeared right when the
        // driver needs it most. Blink only the distance label instead
        // (gold <-> red); the arrow stays visible at all times.
        if (is_urgent_turn) {
            lv_color_t blink = ((millis() / 400) % 2)
                ? lv_color_hex(0xFFD700) : lv_color_hex(0xFF4444);
            lv_obj_set_style_text_color(ui_dist, blink, 0);
        }
    }
    delay(5);
}

static lv_disp_draw_buf_t draw_buf;
static lv_color_t buf[480 * 20];

void setup() {
    Serial.begin(115200);
    pinMode(TFT_BL, OUTPUT); digitalWrite(TFT_BL, HIGH);
    Wire.begin(TOUCH_SDA, TOUCH_SCL); ts.begin();

    // FIX 2026-11-30 (boot crash): LV_CANVAS_BUF_SIZE_TRUE_COLOR already
    // returns BYTES for 16-bit colour (200*220*2 = 88KB). The old code
    // multiplied by sizeof(lv_color_t) again -> 176KB, which malloc()
    // cannot satisfy when PSRAM is off, so the board halted here with
    // "FATAL: Failed to allocate canvas buffer" and the screen kept the
    // previous frame (looks like a stuck splash). Also fall back to
    // internal RAM if the PSRAM alloc fails.
    size_t canvas_size = LV_CANVAS_BUF_SIZE_TRUE_COLOR(CANVAS_W, CANVAS_H);
    cbuf = (psramFound()) ? (lv_color_t *)ps_malloc(canvas_size) : NULL;
    if (cbuf == NULL) cbuf = (lv_color_t *)malloc(canvas_size);
    if (cbuf == NULL) {
        Serial.println("FATAL: Failed to allocate canvas buffer (88KB). Enable PSRAM: Tools > PSRAM > OPI PSRAM");
        while(1) delay(100); // Halt system
    }

    gfx->begin();
    lv_init();
    lv_disp_draw_buf_init(&draw_buf, buf, NULL, 480 * 20);
    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = 480; disp_drv.ver_res = 272;
    disp_drv.flush_cb = [](lv_disp_drv_t *d, const lv_area_t *area, lv_color_t *color_p) {
        uint32_t w = (area->x2 - area->x1 + 1);
        uint32_t h = (area->y2 - area->y1 + 1);
        gfx->draw16bitRGBBitmap(area->x1, area->y1, (uint16_t *)&color_p->full, w, h);
        lv_disp_flush_ready(d);
    };
    disp_drv.draw_buf = &draw_buf;
    lv_disp_drv_register(&disp_drv);

    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = [](lv_indev_drv_t * drv, lv_indev_data_t * data) {
        ts.read();
        if (ts.isTouched) {
            data->state = LV_INDEV_STATE_PR;
            data->point.x = ts.points[0].x; data->point.y = ts.points[0].y;
        } else data->state = LV_INDEV_STATE_REL;
    };
    lv_indev_drv_register(&indev_drv);

    setupSplash();
    setupMainUI();

    chronos.setNotificationCallback(onNotification);
    chronos.setConnectionCallback([](bool c){
        setConnected(c);
        updateStatusRight();
    });
    chronos.begin();

    // UI P0: no more delay(2000) blocking setup — the splash already shows
    // "Đang chờ điện thoại…", and BLE starts advertising right away.
    lv_scr_load(ui_main_screen);
}
