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
lv_obj_t * ui_nav_panel, * ui_canvas_arrow, * ui_dist, * ui_eta, * ui_clock, * ui_speed;
lv_obj_t * ui_msg_panel, * ui_msg_title, * ui_msg_body, * ui_msg_page, * ui_bt_icon, * ui_phone_bat;
lv_obj_t * ui_splash_screen, * ui_main_screen;

// States
uint32_t last_icon_crc = 0;
unsigned long last_nav_update = 0;
const unsigned long NAV_TIMEOUT = 10000;
bool is_urgent_turn = false;

LV_FONT_DECLARE(font_vi_20); 
LV_FONT_DECLARE(font_vi_18); 

// --- 4. FUNCTIONS ---

void updateMsgUI() {
    if (msgCount == 0) return;
    int realIdx = (msgHead - 1 - viewIndex + MAX_HISTORY) % MAX_HISTORY;
    lv_label_set_text(ui_msg_title, msgHistory[realIdx].appName);
    String fullContent = String(msgHistory[realIdx].title) + "\n" + String(msgHistory[realIdx].body);
    lv_label_set_text(ui_msg_body, fullContent.c_str());
    lv_label_set_text_fmt(ui_msg_page, "%d/%d", viewIndex + 1, msgCount);
}

void drawNeonIcon(const uint8_t* bitmap, lv_color_t color) {
    if (cbuf == NULL) return;
    
    // Clear canvas buffer directly
    memset(cbuf, 0, CANVAS_W * CANVAS_H * sizeof(lv_color_t));
    
    int scale = 3;
    int offset_x = (CANVAS_W - (ICON_RES * scale)) / 2;
    int offset_y = 15;

    // Pre-calculate glow color with 30% opacity
    lv_color_t glow_color = lv_color_mix(color, lv_color_black(), 192); // 30% of original color
    lv_color_t core_color = lv_color_white();

    for (int y = 0; y < ICON_RES; y++) {
        for (int x = 0; x < ICON_RES; x++) {
            int byte_idx = (y * ICON_RES + x) / 8;
            int bit_idx = 7 - ((y * ICON_RES + x) % 8);
            if ((bitmap[byte_idx] >> bit_idx) & 0x01) {
                // Draw glow (3x3 area with glow color)
                for (int gy = -1; gy <= 1; gy++) {
                    for (int gx = -1; gx <= 1; gx++) {
                        int px = offset_x + x * scale + gx;
                        int py = offset_y + y * scale + gy;
                        if (px >= 0 && px < CANVAS_W && py >= 0 && py < CANVAS_H) {
                            int buf_idx = py * CANVAS_W + px;
                            // Blend glow color with existing pixel
                            cbuf[buf_idx] = lv_color_mix(glow_color, cbuf[buf_idx], 77); // 30% opacity
                        }
                    }
                }
                // Draw core (3x3 area with white)
                for (int cy = 0; cy < scale; cy++) {
                    for (int cx = 0; cx < scale; cx++) {
                        int px = offset_x + x * scale + cx;
                        int py = offset_y + y * scale + cy;
                        if (px >= 0 && px < CANVAS_W && py >= 0 && py < CANVAS_H) {
                            cbuf[py * CANVAS_W + px] = core_color;
                        }
                    }
                }
            }
        }
    }
    
    // Mark canvas as dirty to trigger redraw
    lv_obj_invalidate(ui_canvas_arrow);
}

void updateHUD() {
    Navigation nav = chronos.getNavigation();
    if (nav.active) {
        last_nav_update = millis();
        lv_obj_clear_flag(ui_nav_panel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(ui_clock, LV_OBJ_FLAG_HIDDEN);

        String dStr = nav.distance;
        int m = (dStr.indexOf("km") == -1) ? dStr.substring(0, dStr.indexOf(" ")).toInt() : 1000;
        lv_color_t theme = (m < 200 && dStr.indexOf("km") == -1) ? lv_color_hex(0xFFD700) : lv_color_hex(0x00BFFF);
        is_urgent_turn = (m < 50 && dStr.indexOf("km") == -1);

        if (nav.hasIcon && nav.iconCRC != last_icon_crc) {
            drawNeonIcon(nav.icon, theme);
            last_icon_crc = nav.iconCRC;
        }

        lv_label_set_text(ui_dist, dStr.c_str());
        lv_obj_set_style_text_color(ui_dist, theme, 0);
        if (nav.eta != "") lv_label_set_text_fmt(ui_eta, "ETA: %s (%s)", nav.eta.c_str(), nav.duration.c_str());
        
        String speedVal = nav.speed;
        if (speedVal == "" || speedVal == "null") speedVal = "0";
        lv_label_set_text_fmt(ui_speed, "%s km/h", speedVal.c_str());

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
        lv_obj_clear_flag(ui_clock, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(ui_clock, chronos.getTime("%H:%M").c_str());
    }
}

// --- 5. UI ---
void setupMainUI() {
    ui_main_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(ui_main_screen, lv_color_hex(0x000000), 0);

    // Panel Nav
    ui_nav_panel = lv_obj_create(ui_main_screen);
    lv_obj_set_size(ui_nav_panel, 200, 272);
    lv_obj_set_style_bg_color(ui_nav_panel, lv_color_hex(0x000000), 0);
    lv_obj_set_style_border_width(ui_nav_panel, 0, 0);

    ui_canvas_arrow = lv_canvas_create(ui_nav_panel);
    lv_canvas_set_buffer(ui_canvas_arrow, cbuf, CANVAS_W, CANVAS_H, LV_IMG_CF_TRUE_COLOR);
    lv_obj_align(ui_canvas_arrow, LV_ALIGN_TOP_MID, 0, 5);

    ui_dist = lv_label_create(ui_nav_panel);
    lv_obj_set_style_text_font(ui_dist, &lv_font_montserrat_48, 0);
    lv_obj_align(ui_dist, LV_ALIGN_BOTTOM_MID, 0, -55);

    ui_eta = lv_label_create(ui_nav_panel);
    lv_obj_set_style_text_font(ui_eta, &font_vi_18, 0);
    lv_obj_set_style_text_color(ui_eta, lv_color_hex(0x888888), 0);
    lv_obj_align(ui_eta, LV_ALIGN_BOTTOM_MID, 0, -10);

    ui_clock = lv_label_create(ui_main_screen);
    lv_obj_set_style_text_font(ui_clock, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(ui_clock, lv_color_hex(0x00BFFF), 0);
    lv_obj_align(ui_clock, LV_ALIGN_CENTER, -120, 0);

    ui_speed = lv_label_create(ui_main_screen);
    lv_obj_set_style_text_font(ui_speed, &font_vi_20, 0);
    lv_obj_set_style_text_color(ui_speed, lv_color_hex(0x00FF00), 0);
    lv_obj_align(ui_speed, LV_ALIGN_TOP_LEFT, 15, 15);

    // Panel Message
    ui_msg_panel = lv_obj_create(ui_main_screen);
    lv_obj_set_size(ui_msg_panel, 270, 230);
    lv_obj_align(ui_msg_panel, LV_ALIGN_TOP_RIGHT, -5, 5);
    lv_obj_set_style_bg_color(ui_msg_panel, lv_color_hex(0x1A1F25), 0);
    lv_obj_set_style_radius(ui_msg_panel, 12, 0);
    lv_obj_add_event_cb(ui_msg_panel, [](lv_event_t * e){
        if(lv_event_get_code(e) == LV_EVENT_GESTURE) {
            lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_get_act());
            if (dir == LV_DIR_LEFT && viewIndex < msgCount - 1) { viewIndex++; updateMsgUI(); }
            else if (dir == LV_DIR_RIGHT && viewIndex > 0) { viewIndex--; updateMsgUI(); }
        }
    }, LV_EVENT_GESTURE, NULL);

    ui_msg_title = lv_label_create(ui_msg_panel);
    lv_obj_set_style_text_font(ui_msg_title, &font_vi_20, 0);
    lv_obj_set_style_text_color(ui_msg_title, lv_color_hex(0xFFD700), 0);
    lv_obj_align(ui_msg_title, LV_ALIGN_TOP_LEFT, 15, 15);

    ui_msg_body = lv_label_create(ui_msg_panel);
    lv_obj_set_width(ui_msg_body, 240);
    lv_label_set_long_mode(ui_msg_body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(ui_msg_body, &font_vi_18, 0);
    lv_obj_set_style_text_color(ui_msg_body, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(ui_msg_body, LV_ALIGN_TOP_LEFT, 15, 50);

    ui_msg_page = lv_label_create(ui_msg_panel);
    lv_obj_align(ui_msg_page, LV_ALIGN_BOTTOM_RIGHT, -15, -10);

    ui_phone_bat = lv_label_create(ui_main_screen);
    lv_obj_align(ui_phone_bat, LV_ALIGN_TOP_RIGHT, -10, -5);
    
    ui_bt_icon = lv_label_create(ui_main_screen);
    lv_obj_align(ui_bt_icon, LV_ALIGN_BOTTOM_RIGHT, -15, -10);
}

// --- 6. SPLASH SCREEN ---
void setupSplash() {
    ui_splash_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(ui_splash_screen, lv_color_hex(0x000000), 0);

    lv_obj_t * logo = lv_label_create(ui_splash_screen);
    lv_label_set_text(logo, "CHRONOS HUD");
    lv_obj_set_style_text_font(logo, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(logo, lv_color_hex(0x00BFFF), 0);
    lv_obj_align(logo, LV_ALIGN_CENTER, 0, 0);
    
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
    viewIndex = 0; updateMsgUI();
}

// --- 8. LOOP & SETUP ---
void loop() {
    lv_timer_handler();
    chronos.loop();
    if (lv_scr_act() == ui_main_screen) {
        updateHUD();
        static uint32_t t_status = 0;
        if (millis() - t_status > 5000) {
            lv_label_set_text_fmt(ui_phone_bat, LV_SYMBOL_BATTERY_FULL " %d%%", chronos.getPhoneBattery());
            t_status = millis();
        }
        if (is_urgent_turn && (millis() / 400) % 2) lv_obj_add_flag(ui_canvas_arrow, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_clear_flag(ui_canvas_arrow, LV_OBJ_FLAG_HIDDEN);
    }
    delay(5);
}

static lv_disp_draw_buf_t draw_buf;
static lv_color_t buf[480 * 20];

void setup() {
    Serial.begin(115200);
    pinMode(TFT_BL, OUTPUT); digitalWrite(TFT_BL, HIGH);
    Wire.begin(TOUCH_SDA, TOUCH_SCL); ts.begin();
    
    size_t canvas_size = LV_CANVAS_BUF_SIZE_TRUE_COLOR(CANVAS_W, CANVAS_H) * sizeof(lv_color_t);
    cbuf = (psramFound()) ? (lv_color_t *)ps_malloc(canvas_size) : (lv_color_t *)malloc(canvas_size);
    if (cbuf == NULL) {
        Serial.println("FATAL: Failed to allocate canvas buffer");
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
        if (ui_bt_icon) lv_label_set_text(ui_bt_icon, c ? LV_SYMBOL_BLUETOOTH " OK" : LV_SYMBOL_CLOSE " DIS");
    });
    chronos.begin();

    // transition from splash to main UI
    delay(2000);
    lv_scr_load(ui_main_screen);
}