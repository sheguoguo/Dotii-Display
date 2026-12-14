#include "ui_language.h"
#include "state_ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "app_state.h"
#include "ble_bridge.h"
#include "board_input.h"
#include "bsp/display.h"
#include "connectivity.h"
#include "device_config.h"
#include "esp_attr.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "lvgl.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include "nvs.h"
#include "sdkconfig.h"
#include "ui_icons.h"
#include "dotii_faces.h"
#include "clock_face.h"

LV_FONT_DECLARE(ui_font_chinese_semibold_24);
LV_FONT_DECLARE(ui_font_bambu_semibold_24);
LV_FONT_DECLARE(ui_font_digits_64);
LV_FONT_DECLARE(ui_font_detail_20);
LV_FONT_DECLARE(ui_font_fixed_20);
LV_FONT_DECLARE(ui_font_clock_93);

#define SCREEN_SIZE 466
#define SAFE_SIZE 358
#define COLOR_BG 0x000000
#define COLOR_SURFACE 0x141A19
#define COLOR_TEXT 0xF1F8F5
#define COLOR_MUTED 0x8E9B97
#define COLOR_BLUE 0x5DA9FF
#define COLOR_BLUE_DARK 0x2F65FF
#define COLOR_BLUE_USAGE 0x3A8DFF
#define COLOR_ORANGE 0xFF9D3D
#define COLOR_CYAN 0x20D6E6
#define COLOR_GREEN 0x42D98C
#define COLOR_BAMBU 0x00AE42
#define COLOR_WARNING 0xF2C66D
#define COLOR_DANGER 0xFF766F
#define PAGE_COUNT 4
/* 非首页停留多久无操作后自动回表情页。 */
#define IDLE_RETURN_HOME_MS 30000u
/* 表情页空闲多久（外部状态一直没有变化）后换成时钟显示。 */
#define IDLE_CLOCK_MS 60000u
/* 时钟屏连续显示这么久之后，插播一次表情。 */
#define CLOCK_FACE_PEEK_INTERVAL_MS 300000u
/* 插播表情的时长，到点回到时钟，如此往复。 */
#define CLOCK_FACE_PEEK_MS 20000u
#define TITLE_HEIGHT 30
#define DISPLAY_ANGLE_DEFAULT_TENTHS 840
#define DISPLAY_ANGLE_MIN_TENTHS 800
#define DISPLAY_ANGLE_MAX_TENTHS 1000

static QueueHandle_t s_snapshot_queue;
/* The UI reads this snapshot from task context; it is not a DMA buffer. */
EXT_RAM_BSS_ATTR static codex_snapshot_t s_snapshot;
static lv_obj_t *s_main;
static lv_obj_t *s_main_content;
static lv_obj_t *s_plus_main;
static lv_obj_t *s_plus_five_arc;
static lv_obj_t *s_plus_weekly_arc;
static lv_obj_t *s_plus_five_percent;
static lv_obj_t *s_plus_weekly_percent;
static lv_obj_t *s_plus_five_reset;
static lv_obj_t *s_plus_weekly_reset;
static lv_obj_t *s_plus_weekly_reset_day;
static lv_obj_t *s_plus_time;
static lv_obj_t *s_plus_status;
static lv_obj_t *s_plus_status_pill;
static lv_obj_t *s_detail;
static lv_obj_t *s_bambu_main;
static lv_obj_t *s_bambu_detail;
static lv_obj_t *s_custom;
static lv_obj_t *s_dotii;
static lv_obj_t *s_control;
static lv_obj_t *s_settings;
static lv_obj_t *s_power;
/* 空闲时钟：表情页的"另一种显示"，仍然算第 0 页。 */
static lv_obj_t *s_clock;
static lv_obj_t *s_clock_arc;
static lv_obj_t *s_clock_time;
static lv_obj_t *s_clock_date;
static int s_clock_last_minute = -1;
static uint32_t s_clock_seconds_zero;
/* 第二套表盘：星屑（深色底 + 底部 1/5 彩色碎屑 + 七段点阵数字）。
   数字按位掉落，哪位掉就溅起该位下方的碎屑；每颗粒子记住 home，落地即归位。 */
#define CLOCK_SPARK_MAX 2300u
#define CLOCK_SPARK_PILE_H (SCREEN_SIZE / 5)               /* 93 px */
#define CLOCK_SPARK_PILE_TOP (SCREEN_SIZE - CLOCK_SPARK_PILE_H)
typedef struct {
    float x, y;
    float hx, hy;      /* home 位置：落地直接回这里，堆形不会变薄 */
    float vx, vy;
    uint8_t size;
    uint8_t color;
    bool rest;
} clock_spark_particle_t;
static clock_spark_particle_t *s_clock_sparks;
static uint16_t s_clock_spark_count;
static lv_obj_t *s_clock_cream_face;
static lv_obj_t *s_clock_spark;
static uint8_t *s_clock_spark_buf;
static lv_obj_t *s_clock_picker;
static lv_obj_t *s_clock_thumb_spark;
static uint8_t *s_clock_thumb_buf;
static uint32_t s_clock_picker_shown_at;
/* 星屑表盘的按位掉落动画 */
static char s_spark_chars[4];
static char s_spark_anim_from[4];
static char s_spark_anim_to[4];
static bool s_spark_anim_changed[4];
static bool s_spark_anim_active;
static bool s_spark_anim_impacted;
static uint32_t s_spark_anim_t0;
static int s_spark_last_minute = -1;
static uint32_t s_spark_active_until;
/* 0 = 奶油兔兔（默认），1 = 星屑。 */
static uint8_t s_clock_face;
/* 时钟屏显示期间定时插播表情：正在插播时为 true，到点自动回时钟。
   状态变化或新图到达会把这个标志清掉，插播循环就此结束。 */
static bool s_clock_peeking;
static uint32_t s_clock_shown_at;
static uint32_t s_clock_peek_started;
/* 最近一次"外部状态变化"（目前是 dotii 状态 token / 自定义内容版本）的时刻。
   换成 DeepSeek harness 数据源之后，这个信号由 harness 上报驱动。 */
static uint32_t s_activity_signal_tick;
/* 自定义页收到新图后自动跳出，必须点一下才回表情页。 */
static bool s_custom_autoshow;
static bool s_custom_revision_seen_valid;
static uint32_t s_custom_image_revision_seen;
static uint32_t s_custom_animation_revision_seen;
static lv_obj_t *s_before_power;
static lv_obj_t *s_before_control;
static lv_obj_t *s_before_screen_saver;
static lv_obj_t *s_current;
static lv_obj_t *s_main_arc;
static lv_obj_t *s_percent;
static lv_obj_t *s_status;
static lv_obj_t *s_status_pill;
static lv_obj_t *s_status_dot;
static lv_obj_t *s_weekly_tokens;
static lv_obj_t *s_reset_day;
static lv_obj_t *s_reset_time;
static lv_obj_t *s_time_main;
static lv_obj_t *s_time_detail;
static lv_obj_t *s_time_bambu_main;
static lv_obj_t *s_time_bambu_detail;
static lv_obj_t *s_bambu_arc;
static lv_obj_t *s_bambu_status;
static lv_obj_t *s_bambu_percent;
static lv_obj_t *s_bambu_remaining;
static lv_obj_t *s_bambu_finish;
static lv_obj_t *s_bambu_status_pill;
static lv_obj_t *s_bambu_status_dot;
static lv_obj_t *s_bambu_camera;
static lv_obj_t *s_bambu_camera_empty;
static lv_obj_t *s_bambu_filename;
static lv_obj_t *s_bambu_filament;
static lv_obj_t *s_bambu_layer;
static lv_obj_t *s_detail_title;
static lv_obj_t *s_detail_meta;
static lv_obj_t *s_user_message;
static lv_obj_t *s_assistant_message;
static lv_obj_t *s_assistant_speaker;
static lv_obj_t *s_assistant_bubble;
static lv_obj_t *s_detail_chat;
static lv_obj_t *s_settings_list;
static lv_obj_t *s_detail_footer;
static lv_obj_t *s_battery_label;
static lv_obj_t *s_settings_wifi;
static lv_obj_t *s_settings_ip;
static lv_obj_t *s_settings_bridge;
/* 页面可见性：NVS 读写函数定义在页面注册表之前，因此这里先声明。 */
static bool s_page_codex_visible = true;
static bool s_page_reminder_visible = true;
static bool s_page_custom_visible = true;
static lv_obj_t *s_settings_reset_button;
static lv_obj_t *s_settings_reset_detail;
/* 久坐提醒设置页的屏幕与状态：必须在 return_from_current 之前声明。 */
static lv_obj_t *s_reminder_setup;
static bool s_reminder_running;
static bool s_reminder_paused;
static uint32_t s_reminder_remaining_ms;
static uint32_t s_reminder_tick_ms;
static lv_obj_t *s_brightness_slider;
static lv_obj_t *s_custom_ring;
static lv_obj_t *s_custom_image;
static lv_obj_t *s_custom_gif;
static lv_obj_t *s_custom_title;
static lv_obj_t *s_custom_value;
static lv_obj_t *s_custom_body;
static lv_obj_t *s_custom_footer;
static lv_obj_t *s_dotii_left_eye;
static lv_obj_t *s_dotii_right_eye;
static lv_obj_t *s_dotii_mouth;
static lv_obj_t *s_dotii_accent_left;
static lv_obj_t *s_dotii_accent_right;
static lv_obj_t *s_dotii_accent_center;
/* 可爱系表情的新图元。心形眼 = 每眼 2 个圆 + 1 个旋转 45 度的方块；
   微笑/大笑 = 弧线嘴与"圆 + 黑色遮罩"切出来的张口；腮红与舌头各一件。 */
static lv_obj_t *s_dotii_face;   /* 位图表情：一次创建，切换 src 即可 */
static lv_obj_t *s_dotii_heart_lobe[4];
static lv_obj_t *s_dotii_heart_body[2];
static lv_obj_t *s_page_dots[PAGE_COUNT][PAGE_COUNT];
static lv_point_t s_press_point;
static uint8_t s_battery = 0xFF;
static bool s_charging;
/* 默认亮度：AMOLED 在室内 30% 已经很亮，原来的 64% 偏刺眼。 */
static int s_brightness = 30;
static int16_t s_display_angle_tenths = DISPLAY_ANGLE_DEFAULT_TENTHS;
static uint32_t s_display_revision;
static uint32_t s_screen_off_timeout_seconds = 60;
static uint32_t s_sleep_timeout_seconds = 300;
static uint32_t s_charging_screen_off_timeout_seconds = 60;
static uint32_t s_charging_sleep_timeout_seconds = 300;
static display_screen_off_page_t s_screen_off_page = DISPLAY_SCREEN_OFF_PAGE_NONE;
static bool s_external_power;
static uint32_t s_last_activity;
static uint32_t s_last_press_event;
static bool s_screen_on = true;
static bool s_screen_saver_active;
static bool s_ignore_next_dotii_click;
static bool s_wake_touch_in_progress;
static bool s_screen_load_pending;
static lv_obj_t *s_pending_screen;
typedef enum {
    TRANSITION_PAGE_FORWARD,
    TRANSITION_PAGE_BACK,
    TRANSITION_CONTROL_DOWN,
    TRANSITION_CONTROL_UP,
    TRANSITION_DIRECT,
} transition_t;
static transition_t s_pending_transition;
static lv_font_t s_ui_font;
static lv_image_dsc_t s_custom_image_dsc;
static uint32_t s_custom_image_revision;
static lv_image_dsc_t s_custom_animation_dsc;
static uint32_t s_custom_animation_revision;
static lv_image_dsc_t s_bambu_camera_dsc;
static uint32_t s_bambu_camera_revision;
static uint8_t *s_bambu_camera_pixels;
static char *s_rendered_conversation;
static codex_task_detail_t *s_detail_task;
static size_t s_detail_task_index;
static size_t s_detail_task_count;
static char s_detail_thread_id[64];
static uint32_t s_dotii_touch_started;
static uint32_t s_dotii_state_started;
static uint32_t s_dotii_state_token;
static uint32_t s_dotii_state_duration_ms;
static dotii_expression_t s_dotii_state_expression;
static bool s_dotii_state_assigned;
static bool s_dotii_state_seen;

typedef struct {
    lv_obj_t *screen;
    lv_obj_t *target;
} page_scroll_pair_t;

static page_scroll_pair_t s_page_scroll_pairs[2];
static size_t s_page_scroll_pair_count;

static bool screen_enabled(lv_obj_t *screen);
static bool page_enabled(uint8_t page);
static lv_obj_t *page_screen(uint8_t page);
static int page_index_of_screen(lv_obj_t *screen);
static lv_obj_t *first_enabled_screen(void);
static lv_obj_t *enabled_return_screen(lv_obj_t *screen);
static void render_codex_detail(void);
static void render_dotii_expression(void);
static void make_page_dots(lv_obj_t *parent, uint8_t active_page);
static void update_page_dots(void);
static lv_color_t color(uint32_t hex);
static void set_screen_background(lv_obj_t *screen);
static void screen_off(void);
static void screen_wake(void);
static bool enter_screen_saver(void);
static bool exit_screen_saver(void);
static lv_obj_t *make_label(lv_obj_t *parent, const char *text,
                            const lv_font_t *font, uint32_t text_color);

static lv_color_t color(uint32_t hex)
{
    return lv_color_hex(hex);
}

static void set_screen_background(lv_obj_t *screen)
{
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(screen, color(COLOR_BG), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(screen, color(COLOR_TEXT), 0);
    lv_obj_set_style_text_font(screen, &ui_font_detail_20, 0);
}

#define lv_label_set_text ui_label_set_text
#define lv_label_set_text_fmt ui_label_set_text_fmt

static lv_obj_t *make_label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t text_color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color(text_color), 0);
    return label;
}

static void size_status_text_box(lv_obj_t *label)
{
    lv_obj_t *box = lv_obj_get_parent(label);
    /* Flex measures untransformed coordinates. Reserve the scaled text and
       its 2px outline so the dot + text group has balanced visible margins. */
    lv_obj_set_size(box, (lv_obj_get_width(label) * 282 + 255) / 256 + 4,
                        (lv_obj_get_height(label) * 282 + 255) / 256 + 4);
    lv_obj_center(label);
}

static void status_text_size_event(lv_event_t *event)
{
    size_status_text_box(lv_event_get_target(event));
}

static void fit_status_pill(lv_obj_t *pill, lv_obj_t *label)
{
    lv_obj_set_width(pill, LV_SIZE_CONTENT);
    lv_obj_set_style_min_width(pill, 138, 0);
    lv_obj_set_style_pad_hor(pill, 6, 0);
    lv_obj_t *box = lv_obj_create(pill);
    lv_obj_remove_style_all(box);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_parent(label, box);
    lv_obj_set_size(label, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_transform_pivot_x(label, LV_PCT(50), 0);
    lv_obj_set_style_transform_pivot_y(label, LV_PCT(50), 0);
    lv_obj_add_event_cb(label, status_text_size_event, LV_EVENT_SIZE_CHANGED, NULL);
    lv_obj_update_layout(label);
    size_status_text_box(label);
}

/* Centering a scaled label by its glyph bounds is unstable because Chinese
   glyph bearings and the transform scale both change the visual center.  Give
   every page title a fixed box and scale around that box's geometric center. */
static lv_obj_t *make_centered_title(lv_obj_t *parent, const char *text,
                                     const lv_font_t *font, int32_t width,
                                     int32_t scale, int32_t outline_width,
                                     int32_t y)
{
    lv_obj_t *title = make_label(parent, text, font, COLOR_TEXT);
    lv_obj_set_size(title, width, TITLE_HEIGHT);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
    if (outline_width > 0) {
        lv_obj_set_style_text_outline_stroke_color(title, color(COLOR_TEXT), 0);
        lv_obj_set_style_text_outline_stroke_width(title, outline_width, 0);
        lv_obj_set_style_text_outline_stroke_opa(title, LV_OPA_COVER, 0);
    }
    if (scale != 256) lv_obj_set_style_transform_scale(title, scale, 0);
    lv_obj_set_style_transform_pivot_x(title, width / 2, 0);
    lv_obj_set_style_transform_pivot_y(title, TITLE_HEIGHT / 2, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, y);
    return title;
}

static lv_obj_t *make_safe(lv_obj_t *screen)
{
    lv_obj_t *safe = lv_obj_create(screen);
    lv_obj_remove_style_all(safe);
    lv_obj_set_size(safe, SAFE_SIZE, SAFE_SIZE);
    lv_obj_center(safe);
    lv_obj_remove_flag(safe, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(safe, LV_OBJ_FLAG_CLICKABLE);
    return safe;
}

static void page_scroll_step(page_scroll_pair_t *pair, bool down)
{
    if (pair == NULL || pair->target == NULL) return;
    lv_obj_update_layout(pair->target);
    if ((down && lv_obj_get_scroll_bottom(pair->target) <= 0) ||
        (!down && lv_obj_get_scroll_top(pair->target) <= 0)) {
        return;
    }
    int32_t step = lv_obj_get_height(pair->target) * 3 / 4;
    int32_t destination = lv_obj_get_scroll_y(pair->target) + (down ? step : -step);
    /* Scrolling moves already-rendered content. Force one complete transformed
       frame for every vertically scrolling page; a rotated partial refresh can
       otherwise leave stale/jagged strips in the newly exposed area. The
       physical reveal direction follows the vertical gesture. */
    bsp_display_transform_set_next_sweep(down ? BSP_DISPLAY_SWEEP_UP :
                                            BSP_DISPLAY_SWEEP_DOWN);
    bsp_display_transform_force_full_refresh();
    lv_obj_scroll_to_y(pair->target, destination, LV_ANIM_OFF);
}

static bool page_scroll_current(bool down)
{
    for (size_t index = 0; index < s_page_scroll_pair_count; ++index) {
        page_scroll_pair_t *pair = &s_page_scroll_pairs[index];
        if (pair->screen == s_current) {
            page_scroll_step(pair, down);
            return true;
        }
    }
    return false;
}

static void register_page_scroll_target(lv_obj_t *screen, lv_obj_t *target)
{
    if (s_page_scroll_pair_count >= sizeof(s_page_scroll_pairs) / sizeof(s_page_scroll_pairs[0])) return;
    page_scroll_pair_t *pair = &s_page_scroll_pairs[s_page_scroll_pair_count++];
    pair->screen = screen;
    pair->target = target;
    /* Native free scrolling is disabled. Each vertical gesture advances a
       deterministic 75% viewport step through page_scroll_step(). */
    lv_obj_remove_flag(target, LV_OBJ_FLAG_SCROLLABLE);
}

static void load_screen_commit(void *user_data)
{
    (void)user_data;
    lv_obj_t *screen = s_pending_screen;
    if (screen == NULL) {
        s_screen_load_pending = false;
        return;
    }

    if (s_pending_transition == TRANSITION_DIRECT) {
        lv_screen_load(screen);
        lv_obj_invalidate(screen);
        lv_refr_now(lv_obj_get_display(screen));
        s_screen_load_pending = false;
        return;
    }

    lv_screen_load_anim(screen,
                        s_pending_transition == TRANSITION_CONTROL_DOWN ? LV_SCREEN_LOAD_ANIM_OVER_BOTTOM :
                        s_pending_transition == TRANSITION_CONTROL_UP ? LV_SCREEN_LOAD_ANIM_OUT_TOP :
                        s_pending_transition == TRANSITION_PAGE_FORWARD ? LV_SCREEN_LOAD_ANIM_MOVE_LEFT :
                        LV_SCREEN_LOAD_ANIM_MOVE_RIGHT,
                        240, 0, false);
}

static void load_screen_with_transition(lv_obj_t *screen, transition_t transition)
{
    if (screen == NULL || screen == s_current || s_screen_load_pending) return;

    /* 离开自定义页就暂停 GIF 解码，回来再继续：否则后台一直解码烧 CPU。 */
    if (s_custom_gif != NULL) {
        if (screen == s_custom) lv_gif_resume(s_custom_gif);
        else lv_gif_pause(s_custom_gif);
    }

    const bsp_display_sweep_t sweep =
        transition == TRANSITION_PAGE_BACK ? BSP_DISPLAY_SWEEP_RIGHT :
        transition == TRANSITION_CONTROL_DOWN ? BSP_DISPLAY_SWEEP_DOWN :
        transition == TRANSITION_CONTROL_UP ? BSP_DISPLAY_SWEEP_UP :
        BSP_DISPLAY_SWEEP_LEFT;
    bsp_display_transform_set_next_sweep(sweep);
    transition = TRANSITION_DIRECT;

    s_current = screen;
    s_last_activity = lv_tick_get();
    /* 任何时候回到表情页（翻页回来、点掉时钟、30 秒兜底），60 秒空闲计时重来。
       否则刚从时钟点回表情，下一拍就又被时钟顶掉。 */
    if (screen == s_dotii) s_activity_signal_tick = s_last_activity;
    s_screen_load_pending = true;
    s_pending_screen = screen;
    s_pending_transition = transition;
    /* Gestures bubble through their old object tree.  Deferring the actual
       switch until that dispatch has finished prevents the old and new screen
       from being flushed during the same gesture transaction. */
    if (lv_async_call(load_screen_commit, NULL) != LV_RESULT_OK) {
        load_screen_commit(NULL);
    }
}

static void load_screen(lv_obj_t *screen, bool forward)
{
    load_screen_with_transition(screen, forward ? TRANSITION_PAGE_FORWARD : TRANSITION_PAGE_BACK);
}

static void screen_loaded_event(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_SCREEN_LOADED) return;
    /* The load animation has already submitted its final frame.  Forcing a
       second full-screen refresh here creates a visible hitch at the end of
       every swipe and is unnecessary with reliable DMA strip buffers. */
    s_pending_screen = NULL;
    s_screen_load_pending = false;
}

static void activity_event(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_PRESSED) {
        if (s_screen_saver_active) {
            const bool was_dotii_saver = s_current == s_dotii;
            exit_screen_saver();
            s_ignore_next_dotii_click = was_dotii_saver;
            s_wake_touch_in_progress = true;
            return;
        }
        if (!s_screen_on) {
            screen_wake();
            s_wake_touch_in_progress = true;
            return;
        }
        lv_indev_t *input = lv_indev_active();
        if (input != NULL) lv_indev_get_point(input, &s_press_point);
        uint32_t now = lv_tick_get();
        if (s_last_press_event != 0 && lv_tick_elaps(s_last_press_event) < 80) return;
        s_last_press_event = now;
        s_last_activity = now;
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_wake_touch_in_progress = false;
    }
}

static void add_activity_event(lv_obj_t *screen)
{
    lv_obj_add_event_cb(screen, activity_event, LV_EVENT_ALL, NULL);
    lv_obj_add_event_cb(screen, screen_loaded_event, LV_EVENT_SCREEN_LOADED, NULL);
}

static void return_from_current(void)
{
    if (s_current == s_settings) load_screen(first_enabled_screen(), false);
    else if (s_current == s_power) load_screen(enabled_return_screen(s_before_power), false);
}

/* 在页面环内前/后翻一页，自动跳过被关闭的页面。 */
static void page_step(int direction)
{
    int page = page_index_of_screen(s_current);
    if (page < 0) return;
    for (int step = 0; step < PAGE_COUNT; ++step) {
        page = (page + direction + PAGE_COUNT) % PAGE_COUNT;
        if (!page_enabled((uint8_t)page)) continue;
        load_screen(page_screen((uint8_t)page), direction > 0);
        return;
    }
}

static void swipe_event(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_GESTURE) return;
    if (s_wake_touch_in_progress) return;
    lv_indev_t *input = lv_indev_active();
    if (input == NULL) return;

    const lv_dir_t direction = lv_indev_get_gesture_dir(input);

    /* 页面环内的页面：左右滑动就是翻页，被关闭的页面直接跳过。 */
    if (page_index_of_screen(s_current) >= 0) {
        if (direction == LV_DIR_LEFT) {
            page_step(1);
            return;
        }
        if (direction == LV_DIR_RIGHT) {
            page_step(-1);
            return;
        }
    }

    if (s_current == s_control && direction == LV_DIR_TOP) {
        load_screen_with_transition(enabled_return_screen(s_before_control), TRANSITION_CONTROL_UP);
    } else if (s_current != s_control && s_current != s_power &&
               direction == LV_DIR_BOTTOM && s_press_point.y <= 80) {
        s_before_control = s_current;
        load_screen_with_transition(s_control, TRANSITION_CONTROL_DOWN);
    } else if (direction == LV_DIR_TOP && page_scroll_current(true)) {
        /* One upward swipe advances one viewport step. */
    } else if (direction == LV_DIR_BOTTOM && page_scroll_current(false)) {
        /* One downward swipe returns one viewport step. */
    } else if (direction == LV_DIR_RIGHT) {
        return_from_current();
    }
}

/* 控制中心只保留"设置"和"电源"两个入口：装上外壳后实体按键基本按不到，
   这两个页面改为纯触摸进入。 */
static void control_settings_event(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    load_screen_with_transition(s_settings, TRANSITION_CONTROL_UP);
}

static void control_power_event(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    /* 电源页右滑返回时按 s_before_power 回退，这里必须记下控制中心。 */
    s_before_power = s_control;
    load_screen_with_transition(s_power, TRANSITION_CONTROL_UP);
}

static void brightness_changed(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) return;
    s_brightness = lv_slider_get_value(lv_event_get_target_obj(event));
    if (s_screen_on) bsp_display_brightness_set(s_brightness);
}

static void screen_off(void)
{
    if (!s_screen_on) return;
    bsp_display_brightness_set(0);
    s_screen_on = false;
}

/* ---- 久坐提醒（本定制版新增）------------------------------------------
 * 一个本地倒计时：默认 60 分钟。到点后整屏闪烁并在屏幕上文字提醒起身活动，
 * 触摸或按键可确认（dismiss），计时器随即重新开始。全部在设备本地完成，
 * 不依赖电脑或网络。 */
#define REMINDER_DEFAULT_MINUTES 60
#define REMINDER_MIN_MINUTES 5
#define REMINDER_MAX_MINUTES 120
#define REMINDER_MINUTE_STEP 5
#define REMINDER_FLASH_PERIOD_MS 400

static lv_obj_t *s_reminder;
static lv_obj_t *s_reminder_title;
static lv_obj_t *s_reminder_body;
static bool s_reminder_visible;
static uint32_t s_reminder_flash_ms;
static bool s_reminder_flash_on;
static uint32_t s_reminder_minutes = REMINDER_DEFAULT_MINUTES;
/* 自动重复：确认提醒后自动开始下一轮，屏幕直接回表情页；下一轮照常在
   久坐提醒页显示倒计时（可暂停/停止）。开关状态存 NVS，缺省打开。 */
static bool s_reminder_auto_repeat = true;
static void save_reminder_auto_repeat(void);

/* 设置页控件：idle 状态显示开关 + 分钟调节 + 开始，running 状态显示倒计时。
   两套控件都常驻，靠显隐切换，避免运行时反复创建对象。 */
static lv_obj_t *s_reminder_idle_box;
static lv_obj_t *s_reminder_run_box;
static lv_obj_t *s_reminder_switch;
static lv_obj_t *s_reminder_auto_switch;
static lv_obj_t *s_reminder_minutes_label;
static lv_obj_t *s_reminder_countdown_minutes;
static lv_obj_t *s_reminder_countdown_seconds;
static lv_obj_t *s_reminder_state_label;
static lv_obj_t *s_settings_reminder_detail;

static void render_reminder_flash(void)
{
    if (s_reminder == NULL) return;
    /* 提醒页保持浅底深字（保证文字始终可读），闪烁靠边框光晕的明暗交替：
       亮橙边框 + 亮橙内发光 与 暗色边框 之间切换，视觉上足够醒目，
       又不会因为背景忽明忽暗让文字瞬间不可读。 */
    if (s_reminder_flash_on) {
        lv_obj_set_style_border_width(s_reminder, 14, 0);
        lv_obj_set_style_border_color(s_reminder, color(0xFF5A3D), 0);
        lv_obj_set_style_border_opa(s_reminder, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(s_reminder, color(0xFFE3DB), 0);
    } else {
        lv_obj_set_style_border_width(s_reminder, 14, 0);
        lv_obj_set_style_border_color(s_reminder, color(0x6B2A18), 0);
        lv_obj_set_style_border_opa(s_reminder, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(s_reminder, color(0xFFF3EF), 0);
    }
}

static void show_reminder(void)
{
    if (s_reminder == NULL) return;
    s_reminder_visible = true;
    s_reminder_flash_on = true;
    if (!s_screen_on) screen_wake();
    render_reminder_flash();
    load_screen(s_reminder, true);
}

/* ---- 倒计时状态机：以"剩余毫秒"为准，运行中按增量扣减 ----------------
   不存绝对到期时刻，暂停/继续只需重置增量基准，避免累积误差。 */
static void reminder_render(void)
{
    if (s_reminder_setup == NULL) return;
    const uint32_t total_seconds = (s_reminder_remaining_ms + 999u) / 1000u;
    if (s_reminder_running) {
        lv_obj_add_flag(s_reminder_idle_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_reminder_run_box, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text_fmt(s_reminder_countdown_minutes, "%02u",
                              (unsigned)(total_seconds / 60u));
        lv_label_set_text_fmt(s_reminder_countdown_seconds, "%02u",
                              (unsigned)(total_seconds % 60u));
        lv_label_set_text(s_reminder_state_label,
                          s_reminder_paused ? ui_tr("已暂停 · 点击继续") : ui_tr("点击暂停"));
        lv_obj_set_style_text_color(s_reminder_state_label,
                                    color(s_reminder_paused ? COLOR_WARNING : COLOR_MUTED), 0);
    } else {
        lv_obj_remove_flag(s_reminder_idle_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_reminder_run_box, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text_fmt(s_reminder_minutes_label, ui_tr("%u 分钟"),
                              (unsigned)s_reminder_minutes);
    }
    if (s_reminder_switch != NULL) {
        if (s_reminder_running) lv_obj_add_state(s_reminder_switch, LV_STATE_CHECKED);
        else lv_obj_remove_state(s_reminder_switch, LV_STATE_CHECKED);
    }
    if (s_settings_reminder_detail != NULL) {
        if (s_reminder_running) {
            lv_label_set_text_fmt(s_settings_reminder_detail, ui_tr("倒计时 %02u:%02u"),
                                  (unsigned)(total_seconds / 60u),
                                  (unsigned)(total_seconds % 60u));
        } else {
            lv_label_set_text_fmt(s_settings_reminder_detail, ui_tr("已停止 · %u 分钟"),
                                  (unsigned)s_reminder_minutes);
        }
    }
}

static void reminder_start(void)
{
    s_reminder_running = true;
    s_reminder_paused = false;
    s_reminder_remaining_ms = s_reminder_minutes * 60u * 1000u;
    s_reminder_tick_ms = lv_tick_get();
    reminder_render();
}

static void reminder_stop(void)
{
    s_reminder_running = false;
    s_reminder_paused = false;
    s_reminder_remaining_ms = s_reminder_minutes * 60u * 1000u;
    reminder_render();
}

static void reminder_sync(void)
{
    if (!s_reminder_running || s_reminder_paused) return;
    const uint32_t now = lv_tick_get();
    const uint32_t elapsed = now - s_reminder_tick_ms;
    s_reminder_tick_ms = now;
    s_reminder_remaining_ms = elapsed >= s_reminder_remaining_ms
        ? 0 : s_reminder_remaining_ms - elapsed;
}

static void reminder_toggle_pause(void)
{
    if (!s_reminder_running) return;
    if (s_reminder_paused) {
        s_reminder_tick_ms = lv_tick_get();
        s_reminder_paused = false;
    } else {
        reminder_sync();
        s_reminder_paused = true;
    }
    reminder_render();
}

static void reminder_switch_event(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) return;
    if (lv_obj_has_state(s_reminder_switch, LV_STATE_CHECKED)) reminder_start();
    else reminder_stop();
}

static void reminder_auto_event(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) return;
    s_reminder_auto_repeat = lv_obj_has_state(s_reminder_auto_switch, LV_STATE_CHECKED);
    save_reminder_auto_repeat();
    reminder_render();
}

static void reminder_minutes_event(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED || s_reminder_running) return;
    const int delta = (int)(intptr_t)lv_event_get_user_data(event);
    int next = (int)s_reminder_minutes + delta;
    if (next < REMINDER_MIN_MINUTES) next = REMINDER_MIN_MINUTES;
    if (next > REMINDER_MAX_MINUTES) next = REMINDER_MAX_MINUTES;
    s_reminder_minutes = (uint32_t)next;
    s_reminder_remaining_ms = s_reminder_minutes * 60u * 1000u;
    reminder_render();
}

static void reminder_start_event(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    reminder_start();
}

static void reminder_stop_event(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    reminder_stop();
}

static void reminder_pause_event(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    reminder_toggle_pause();
}

static void dismiss_reminder(void)
{
    if (!s_reminder_visible) return;
    s_reminder_visible = false;
    s_reminder_flash_on = false;
    /* 自动重复打开：确认后立刻开始下一轮，省得每次回设置页点开始。
       关闭：取消续跑，本轮到此结束，需要手动重开。 */
    if (s_reminder_auto_repeat) reminder_start();
    else reminder_stop();
    /* 确认后一律直接回表情页，不在提醒界面停留。 */
    load_screen(page_screen(0), false);
}

static void reminder_timer(lv_timer_t *timer)
{
    (void)timer;
    const uint32_t now = lv_tick_get();
    if (s_reminder_running && !s_reminder_paused) {
        reminder_sync();
        if (s_reminder_remaining_ms == 0 && !s_reminder_visible) {
            s_reminder_running = false;
            s_reminder_flash_ms = now;
            show_reminder();
            reminder_render();
            return;
        }
        /* 只在设置页可见时刷新秒数，其他页面由设置卡片自己显示。 */
        if (s_current == s_reminder_setup || s_current == s_settings) reminder_render();
    }
    if (!s_reminder_visible) return;
    /* 只翻转底色，不改写 s_last_activity：后者是"屏幕无操作"的时钟，
       若在提醒期间持续刷新，会阻止原设计的待机表情与自动深睡判定。
       熄屏与深睡由 ui_timer 中的 s_reminder_visible 早退单独挡住。 */
    if (now - s_reminder_flash_ms >= REMINDER_FLASH_PERIOD_MS) {
        s_reminder_flash_ms = now;
        s_reminder_flash_on = !s_reminder_flash_on;
        render_reminder_flash();
    }
}

static void reminder_event(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_SHORT_CLICKED) return;
    dismiss_reminder();
}

static void build_reminder(void)
{
    s_reminder = lv_obj_create(NULL);
    /* 提醒页是浅底深字（与其余深色页面不同），因为它必须在第一时间
       被"看懂"，对比度优先于观感统一。 */
    lv_obj_remove_flag(s_reminder, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(s_reminder, color(0xFFE3DB), 0);
    lv_obj_set_style_bg_opa(s_reminder, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_reminder, 14, 0);
    lv_obj_set_style_border_color(s_reminder, color(0xFF5A3D), 0);
    lv_obj_set_style_border_opa(s_reminder, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_reminder, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_reminder, reminder_event, LV_EVENT_SHORT_CLICKED, NULL);

    s_reminder_title = make_label(s_reminder, ui_tr("该活动身体了"), &ui_font_chinese_semibold_24,
                                  0x5A1B08);
    lv_obj_align(s_reminder_title, LV_ALIGN_CENTER, 0, -40);

    s_reminder_body = make_label(s_reminder, ui_tr("别一直盯着电脑，起身走两步"), &s_ui_font,
                                 0x6B2A18);
    lv_obj_align(s_reminder_body, LV_ALIGN_CENTER, 0, 20);

    lv_obj_t *hint = make_label(s_reminder, ui_tr("触摸屏幕继续"), &s_ui_font, 0x8A4A36);
    lv_obj_align(hint, LV_ALIGN_CENTER, 0, 80);
}

/* 加减号用矩形拼，不走字体：digits_64 里 '+' 的字形在 46px 圆钮内会画成
 * 一根竖条加两条细线（缺横向笔画），实机上是明显缺陷。 */
static void make_step_icon(lv_obj_t *parent, bool plus)
{
    const lv_color_t ink = color(COLOR_TEXT);
    lv_obj_t *horizontal = lv_obj_create(parent);
    lv_obj_remove_style_all(horizontal);
    lv_obj_remove_flag(horizontal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(horizontal, 22, 4);
    lv_obj_set_style_radius(horizontal, 2, 0);
    lv_obj_set_style_bg_color(horizontal, ink, 0);
    lv_obj_set_style_bg_opa(horizontal, LV_OPA_COVER, 0);
    lv_obj_center(horizontal);
    if (!plus) return;

    lv_obj_t *vertical = lv_obj_create(parent);
    lv_obj_remove_style_all(vertical);
    lv_obj_remove_flag(vertical, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(vertical, 4, 22);
    lv_obj_set_style_radius(vertical, 2, 0);
    lv_obj_set_style_bg_color(vertical, ink, 0);
    lv_obj_set_style_bg_opa(vertical, LV_OPA_COVER, 0);
    lv_obj_center(vertical);
}

static void build_reminder_setup(void)
{
    s_reminder_setup = lv_obj_create(NULL);
    set_screen_background(s_reminder_setup);
    add_activity_event(s_reminder_setup);
    lv_obj_add_event_cb(s_reminder_setup, swipe_event, LV_EVENT_GESTURE, NULL);

    lv_obj_t *safe = make_safe(s_reminder_setup);
    make_centered_title(safe, ui_tr("久坐提醒"), &ui_font_detail_20, 336, 256, 1, -2);

    /* ---- 未开始：开关 + 分钟调节 + 开始 ---- */
    s_reminder_idle_box = lv_obj_create(safe);
    lv_obj_remove_style_all(s_reminder_idle_box);
    lv_obj_set_size(s_reminder_idle_box, 334, 292);
    lv_obj_align(s_reminder_idle_box, LV_ALIGN_TOP_MID, 0, 28);
    lv_obj_set_flex_flow(s_reminder_idle_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_reminder_idle_box, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_reminder_idle_box, 14, 0);
    lv_obj_remove_flag(s_reminder_idle_box, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *switch_row = lv_obj_create(s_reminder_idle_box);
    lv_obj_remove_style_all(switch_row);
    lv_obj_set_size(switch_row, LV_PCT(100), 58);
    lv_obj_set_style_radius(switch_row, 18, 0);
    lv_obj_set_style_bg_color(switch_row, color(COLOR_SURFACE), 0);
    lv_obj_set_style_bg_opa(switch_row, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(switch_row, 18, 0);
    lv_obj_remove_flag(switch_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *switch_text = make_label(switch_row, ui_tr("启用计时"), &ui_font_detail_20, COLOR_TEXT);
    lv_obj_align(switch_text, LV_ALIGN_LEFT_MID, 0, 0);
    s_reminder_switch = lv_switch_create(switch_row);
    lv_obj_set_size(s_reminder_switch, 66, 36);
    lv_obj_align(s_reminder_switch, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(s_reminder_switch, reminder_switch_event, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *minutes_row = lv_obj_create(s_reminder_idle_box);
    lv_obj_remove_style_all(minutes_row);
    lv_obj_set_size(minutes_row, LV_PCT(100), 58);
    lv_obj_set_style_radius(minutes_row, 18, 0);
    lv_obj_set_style_bg_color(minutes_row, color(COLOR_SURFACE), 0);
    lv_obj_set_style_bg_opa(minutes_row, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(minutes_row, 12, 0);
    lv_obj_remove_flag(minutes_row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *minus = lv_button_create(minutes_row);
    lv_obj_set_size(minus, 46, 46);
    lv_obj_set_style_radius(minus, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(minus, color(0x232B29), 0);
    lv_obj_set_style_bg_color(minus, color(0x323C39), LV_STATE_PRESSED);
    lv_obj_align(minus, LV_ALIGN_LEFT_MID, 0, 0);
    make_step_icon(minus, false);
    lv_obj_add_event_cb(minus, reminder_minutes_event, LV_EVENT_CLICKED,
                        (void *)(intptr_t)(-REMINDER_MINUTE_STEP));

    s_reminder_minutes_label = make_label(minutes_row, ui_tr("60 分钟"), &ui_font_detail_20, COLOR_TEXT);
    lv_obj_center(s_reminder_minutes_label);

    lv_obj_t *plus = lv_button_create(minutes_row);
    lv_obj_set_size(plus, 46, 46);
    lv_obj_set_style_radius(plus, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(plus, color(0x232B29), 0);
    lv_obj_set_style_bg_color(plus, color(0x323C39), LV_STATE_PRESSED);
    lv_obj_align(plus, LV_ALIGN_RIGHT_MID, 0, 0);
    make_step_icon(plus, true);
    lv_obj_add_event_cb(plus, reminder_minutes_event, LV_EVENT_CLICKED,
                        (void *)(intptr_t)REMINDER_MINUTE_STEP);

    /* 自动重复：打开后，点掉提醒即自动开始下一轮，且该轮不再占屏显示。 */
    lv_obj_t *auto_row = lv_obj_create(s_reminder_idle_box);
    lv_obj_remove_style_all(auto_row);
    lv_obj_set_size(auto_row, LV_PCT(100), 58);
    lv_obj_set_style_radius(auto_row, 18, 0);
    lv_obj_set_style_bg_color(auto_row, color(COLOR_SURFACE), 0);
    lv_obj_set_style_bg_opa(auto_row, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(auto_row, 18, 0);
    lv_obj_remove_flag(auto_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *auto_text = make_label(auto_row, ui_tr("自动重复"), &ui_font_detail_20, COLOR_TEXT);
    lv_obj_align(auto_text, LV_ALIGN_LEFT_MID, 0, 0);
    s_reminder_auto_switch = lv_switch_create(auto_row);
    lv_obj_set_size(s_reminder_auto_switch, 66, 36);
    lv_obj_align(s_reminder_auto_switch, LV_ALIGN_RIGHT_MID, 0, 0);
    if (s_reminder_auto_repeat) lv_obj_add_state(s_reminder_auto_switch, LV_STATE_CHECKED);
    lv_obj_add_event_cb(s_reminder_auto_switch, reminder_auto_event, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *start = lv_button_create(s_reminder_idle_box);
    lv_obj_set_size(start, 210, 58);
    lv_obj_set_style_radius(start, 20, 0);
    lv_obj_set_style_bg_color(start, color(COLOR_BLUE_DARK), 0);
    lv_obj_t *start_text = make_label(start, ui_tr("开始计时"), &ui_font_detail_20, COLOR_TEXT);
    lv_obj_center(start_text);
    lv_obj_add_event_cb(start, reminder_start_event, LV_EVENT_CLICKED, NULL);

    /* ---- 计时中：倒计时大字 + 点击暂停 + 停止 ---- */
    s_reminder_run_box = lv_obj_create(safe);
    lv_obj_remove_style_all(s_reminder_run_box);
    lv_obj_set_size(s_reminder_run_box, 334, 292);
    lv_obj_align(s_reminder_run_box, LV_ALIGN_TOP_MID, 0, 28);
    lv_obj_set_flex_flow(s_reminder_run_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_reminder_run_box, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_reminder_run_box, 10, 0);
    lv_obj_remove_flag(s_reminder_run_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_reminder_run_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_reminder_run_box, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_reminder_run_box, reminder_pause_event, LV_EVENT_CLICKED, NULL);

    lv_obj_t *clock_row = lv_obj_create(s_reminder_run_box);
    lv_obj_remove_style_all(clock_row);
    lv_obj_set_size(clock_row, LV_PCT(100), 86);
    lv_obj_set_flex_flow(clock_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(clock_row, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(clock_row, 6, 0);
    lv_obj_remove_flag(clock_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(clock_row, LV_OBJ_FLAG_CLICKABLE);

    s_reminder_countdown_minutes = make_label(clock_row, "60", &ui_font_digits_64, COLOR_TEXT);
    lv_obj_t *colon = make_label(clock_row, ":", &ui_font_detail_20, COLOR_MUTED);
    lv_obj_set_style_transform_scale(colon, 600, 0);
    s_reminder_countdown_seconds = make_label(clock_row, "00", &ui_font_digits_64, COLOR_TEXT);

    s_reminder_state_label = make_label(s_reminder_run_box, ui_tr("点击暂停"), &s_ui_font, COLOR_MUTED);

    lv_obj_t *stop = lv_button_create(s_reminder_run_box);
    lv_obj_set_size(stop, 170, 52);
    lv_obj_set_style_radius(stop, 18, 0);
    lv_obj_set_style_bg_color(stop, color(0x3A1F1D), 0);
    lv_obj_set_style_bg_color(stop, color(0x4E2A26), LV_STATE_PRESSED);
    lv_obj_t *stop_text = make_label(stop, ui_tr("停止"), &ui_font_detail_20, COLOR_DANGER);
    lv_obj_center(stop_text);
    lv_obj_add_event_cb(stop, reminder_stop_event, LV_EVENT_CLICKED, NULL);

    /* 该页现在是页面环里的一页，补上页点阵提示可左右切换。 */
    make_page_dots(safe, 2);
    reminder_render();
}

static void screen_wake(void)
{
    if (s_screen_on) return;
    bsp_display_brightness_set(s_brightness);
    s_screen_on = true;
    s_last_activity = lv_tick_get();
}

static lv_obj_t *screen_saver_target(void)
{
    /* An explicit saver choice is independent from the normal page-cycle
       switches: disabling a page should not silently change the selected
       ambient page. */
    if (s_screen_off_page == DISPLAY_SCREEN_OFF_PAGE_CUSTOM) {
        return s_page_custom_visible ? s_custom : NULL;
    }
    if (s_screen_off_page == DISPLAY_SCREEN_OFF_PAGE_DOTII) {
        return s_dotii;
    }
    return NULL;
}

static bool enter_screen_saver(void)
{
    if (s_screen_saver_active) return true;
    lv_obj_t *target = screen_saver_target();
    if (target == NULL || s_current == NULL) return false;
    s_before_screen_saver = s_current;
    s_screen_saver_active = true;
    if (target != s_current) {
        /* Loading the saver must not restart the inactivity clock: the
           configured sleep deadline is measured from the user's last input. */
        const uint32_t last_activity = s_last_activity;
        load_screen_with_transition(target, TRANSITION_DIRECT);
        s_last_activity = last_activity;
    } else {
        lv_obj_invalidate(target);
    }
    return true;
}

static bool exit_screen_saver(void)
{
    if (!s_screen_saver_active) return false;
    s_screen_saver_active = false;
    lv_obj_t *return_screen = enabled_return_screen(s_before_screen_saver);
    s_before_screen_saver = NULL;
    s_last_activity = lv_tick_get();
    if (return_screen != NULL && return_screen != s_current) {
        load_screen_with_transition(return_screen, TRANSITION_DIRECT);
    } else if (s_current != NULL) {
        lv_obj_invalidate(s_current);
    }
    return true;
}

static void load_persisted_settings(void)
{
    nvs_handle_t handle;
    if (nvs_open("display_ui", NVS_READONLY, &handle) != ESP_OK) return;
    if (nvs_get_u32(handle, "sleep_sec", &s_sleep_timeout_seconds) != ESP_OK) {
        static const uint32_t legacy_seconds[] = {5, 10, 30, 60, 300, 0, 300};
        uint8_t legacy_option = 4;
        if (nvs_get_u8(handle, "timeout", &legacy_option) == ESP_OK && legacy_option < 7) {
            s_sleep_timeout_seconds = legacy_seconds[legacy_option];
        }
    }
    if (s_sleep_timeout_seconds == 5) s_sleep_timeout_seconds = 10;
    if (nvs_get_u32(handle, "off_sec", &s_screen_off_timeout_seconds) != ESP_OK) {
        s_screen_off_timeout_seconds = s_sleep_timeout_seconds == 0 ? 60 :
                                       s_sleep_timeout_seconds;
    }
    if (s_screen_off_timeout_seconds == 5) s_screen_off_timeout_seconds = 10;
    if (s_screen_off_timeout_seconds == 0 && s_sleep_timeout_seconds != 0) {
        s_screen_off_timeout_seconds = s_sleep_timeout_seconds;
    } else if (s_screen_off_timeout_seconds != 0 && s_sleep_timeout_seconds != 0 &&
               s_sleep_timeout_seconds < s_screen_off_timeout_seconds) {
        s_screen_off_timeout_seconds = s_sleep_timeout_seconds;
    }
    if (nvs_get_u32(handle, "chg_off_sec", &s_charging_screen_off_timeout_seconds) != ESP_OK) {
        s_charging_screen_off_timeout_seconds = s_screen_off_timeout_seconds;
    }
    if (nvs_get_u32(handle, "chg_sleep_sec", &s_charging_sleep_timeout_seconds) != ESP_OK) {
        s_charging_sleep_timeout_seconds = s_sleep_timeout_seconds;
    }
    if (s_charging_screen_off_timeout_seconds == 5) s_charging_screen_off_timeout_seconds = 10;
    if (s_charging_sleep_timeout_seconds == 5) s_charging_sleep_timeout_seconds = 10;
    if (s_charging_screen_off_timeout_seconds == 0 && s_charging_sleep_timeout_seconds != 0) {
        s_charging_screen_off_timeout_seconds = s_charging_sleep_timeout_seconds;
    } else if (s_charging_screen_off_timeout_seconds != 0 && s_charging_sleep_timeout_seconds != 0 &&
               s_charging_sleep_timeout_seconds < s_charging_screen_off_timeout_seconds) {
        s_charging_screen_off_timeout_seconds = s_charging_sleep_timeout_seconds;
    }
    uint8_t screen_off_page = DISPLAY_SCREEN_OFF_PAGE_NONE;
    if (nvs_get_u8(handle, "off_page", &screen_off_page) == ESP_OK &&
        screen_off_page <= DISPLAY_SCREEN_OFF_PAGE_DOTII) {
        s_screen_off_page = (display_screen_off_page_t)screen_off_page;
    }
    int16_t angle;
    if (nvs_get_i16(handle, "dock_angle", &angle) == ESP_OK &&
        angle >= DISPLAY_ANGLE_MIN_TENTHS && angle <= DISPLAY_ANGLE_MAX_TENTHS) {
        s_display_angle_tenths = angle;
    }
    nvs_get_u32(handle, "display_rev", &s_display_revision);
    /* 页面可见性：缺省全开。表情页恒显示，没有对应键。 */
    uint8_t page_visible = 1;
    if (nvs_get_u8(handle, "pg_codex", &page_visible) == ESP_OK) {
        s_page_codex_visible = page_visible != 0;
    }
    page_visible = 1;
    if (nvs_get_u8(handle, "pg_remind", &page_visible) == ESP_OK) {
        s_page_reminder_visible = page_visible != 0;
    }
    page_visible = 1;
    if (nvs_get_u8(handle, "pg_custom", &page_visible) == ESP_OK) {
        s_page_custom_visible = page_visible != 0;
    }
    /* 久坐提醒的"自动重复"开关：缺省打开，读到旧值才覆盖。 */
    uint8_t auto_repeat = 1;
    if (nvs_get_u8(handle, "rem_auto", &auto_repeat) == ESP_OK) {
        s_reminder_auto_repeat = auto_repeat != 0;
    }
    /* 时钟表盘：0 奶油兔兔 / 1 星屑，缺省奶油兔兔。 */
    if (nvs_get_u8(handle, "clock_face", &s_clock_face) != ESP_OK || s_clock_face > 1) {
        s_clock_face = 0;
    }
    nvs_close(handle);
}

/* 页面可见性单独存，避免和快照下发的显示设置互相覆盖。 */
static void save_page_visibility(void)
{
    nvs_handle_t handle;
    if (nvs_open("display_ui", NVS_READWRITE, &handle) != ESP_OK) return;
    esp_err_t codex_result = nvs_set_u8(handle, "pg_codex", s_page_codex_visible ? 1 : 0);
    esp_err_t reminder_result = nvs_set_u8(handle, "pg_remind", s_page_reminder_visible ? 1 : 0);
    esp_err_t custom_result = nvs_set_u8(handle, "pg_custom", s_page_custom_visible ? 1 : 0);
    if (codex_result == ESP_OK && reminder_result == ESP_OK && custom_result == ESP_OK) {
        nvs_commit(handle);
    }
    nvs_close(handle);
}

/* 自动重复开关单独存，改动即时落盘（不依赖退出设置页）。 */
static void save_reminder_auto_repeat(void)
{
    nvs_handle_t handle;
    if (nvs_open("display_ui", NVS_READWRITE, &handle) != ESP_OK) return;
    if (nvs_set_u8(handle, "rem_auto", s_reminder_auto_repeat ? 1 : 0) == ESP_OK) nvs_commit(handle);
    nvs_close(handle);
}

/* 时钟表盘选择即时落盘，断电保持。 */
static void save_clock_face(void)
{
    nvs_handle_t handle;
    if (nvs_open("display_ui", NVS_READWRITE, &handle) != ESP_OK) return;
    if (nvs_set_u8(handle, "clock_face", s_clock_face) == ESP_OK) nvs_commit(handle);
    nvs_close(handle);
}

static void save_display_settings(void)
{
    nvs_handle_t handle;
    if (nvs_open("display_ui", NVS_READWRITE, &handle) != ESP_OK) return;
    esp_err_t angle_result = nvs_set_i16(handle, "dock_angle", s_display_angle_tenths);
    esp_err_t revision_result = nvs_set_u32(handle, "display_rev", s_display_revision);
    esp_err_t off_result = nvs_set_u32(handle, "off_sec", s_screen_off_timeout_seconds);
    esp_err_t sleep_result = nvs_set_u32(handle, "sleep_sec", s_sleep_timeout_seconds);
    esp_err_t charging_off_result = nvs_set_u32(handle, "chg_off_sec", s_charging_screen_off_timeout_seconds);
    esp_err_t charging_sleep_result = nvs_set_u32(handle, "chg_sleep_sec", s_charging_sleep_timeout_seconds);
    esp_err_t screen_off_page_result = nvs_set_u8(handle, "off_page", (uint8_t)s_screen_off_page);
    if (angle_result == ESP_OK && revision_result == ESP_OK &&
        off_result == ESP_OK && sleep_result == ESP_OK && charging_off_result == ESP_OK &&
        charging_sleep_result == ESP_OK && screen_off_page_result == ESP_OK) nvs_commit(handle);
    nvs_close(handle);
}

static void refresh_clicked(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) connectivity_request_refresh();
}

static void restart_hold_anim_exec(void *object, int32_t value)
{
    lv_color_t mixed = lv_color_mix(color(0x286348), color(0x173D2D), (uint8_t)value);
    lv_obj_set_style_bg_color((lv_obj_t *)object, mixed, 0);
    lv_obj_set_style_bg_color((lv_obj_t *)object, mixed, LV_STATE_PRESSED);
}

static void shutdown_hold_anim_exec(void *object, int32_t value)
{
    lv_color_t mixed = lv_color_mix(color(0x682A28), color(0x3A1D1D), (uint8_t)value);
    lv_obj_set_style_bg_color((lv_obj_t *)object, mixed, 0);
    lv_obj_set_style_bg_color((lv_obj_t *)object, mixed, LV_STATE_PRESSED);
}

static void provisioning_reset_hold_anim_exec(void *object, int32_t value)
{
    lv_color_t mixed = lv_color_mix(color(0x682A28), color(0x321A1A), (uint8_t)value);
    lv_obj_set_style_bg_color((lv_obj_t *)object, mixed, 0);
    lv_obj_set_style_bg_color((lv_obj_t *)object, mixed, LV_STATE_PRESSED);
}

static void provisioning_reset_anim_done(lv_anim_t *animation)
{
    (void)animation;
    esp_err_t config_error = device_config_clear_provisioning();
    if (config_error != ESP_OK) {
        lv_label_set_text(s_settings_reset_detail, ui_tr("重置失败，请重试"));
        lv_obj_set_style_bg_color(s_settings_reset_button, color(0x321A1A), 0);
        lv_obj_set_style_bg_color(s_settings_reset_button, color(0x4A2422), LV_STATE_PRESSED);
        return;
    }
    (void)ble_bridge_clear_bonds();
    lv_label_set_text(s_settings_reset_detail, ui_tr("已清除，正在重新启动"));
    esp_restart();
}

static void provisioning_reset_event(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    lv_obj_t *button = lv_event_get_current_target(event);
    if (code == LV_EVENT_PRESSED) {
        lv_label_set_text(s_settings_reset_detail, ui_tr("继续按住以确认"));
        lv_anim_t animation;
        lv_anim_init(&animation);
        lv_anim_set_var(&animation, button);
        lv_anim_set_values(&animation, 0, 255);
        lv_anim_set_duration(&animation, 1200);
        lv_anim_set_exec_cb(&animation, provisioning_reset_hold_anim_exec);
        lv_anim_set_completed_cb(&animation, provisioning_reset_anim_done);
        lv_anim_start(&animation);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        lv_anim_delete(button, provisioning_reset_hold_anim_exec);
        lv_obj_set_style_bg_color(button, color(0x321A1A), 0);
        lv_obj_set_style_bg_color(button, color(0x4A2422), LV_STATE_PRESSED);
        lv_label_set_text(s_settings_reset_detail, ui_tr("长按 1.2 秒，清除配网信息"));
    }
}

static void restart_anim_done(lv_anim_t *animation)
{
    (void)animation;
    esp_restart();
}

static void restart_event(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    lv_obj_t *button = lv_event_get_current_target(event);
    if (code == LV_EVENT_PRESSED) {
        lv_anim_t animation;
        lv_anim_init(&animation);
        lv_anim_set_var(&animation, button);
        lv_anim_set_values(&animation, 0, 255);
        lv_anim_set_duration(&animation, 1200);
        lv_anim_set_exec_cb(&animation, restart_hold_anim_exec);
        lv_anim_set_completed_cb(&animation, restart_anim_done);
        lv_anim_start(&animation);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        lv_anim_delete(button, restart_hold_anim_exec);
        lv_obj_set_style_bg_color(button, color(0x173D2D), 0);
        lv_obj_set_style_bg_color(button, color(0x214F3A), LV_STATE_PRESSED);
    }
}

static void shutdown_anim_done(lv_anim_t *animation)
{
    (void)animation;
    board_input_request_shutdown();
}

static void shutdown_event(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    lv_obj_t *button = lv_event_get_current_target(event);
    if (code == LV_EVENT_PRESSED) {
        lv_anim_t animation;
        lv_anim_init(&animation);
        lv_anim_set_var(&animation, button);
        lv_anim_set_values(&animation, 0, 255);
        lv_anim_set_duration(&animation, 1200);
        lv_anim_set_exec_cb(&animation, shutdown_hold_anim_exec);
        lv_anim_set_completed_cb(&animation, shutdown_anim_done);
        lv_anim_start(&animation);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        lv_anim_delete(button, shutdown_hold_anim_exec);
        lv_obj_set_style_bg_color(button, color(0x3A1D1D), 0);
        lv_obj_set_style_bg_color(button, color(0x572725), LV_STATE_PRESSED);
    }
}

static lv_obj_t *make_metric(lv_obj_t *parent, const char *value, const char *caption, int x)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, 132, 56);
    lv_obj_set_pos(box, x, 346);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *value_label = make_label(box, value, &lv_font_montserrat_22, COLOR_TEXT);
    lv_obj_align(value_label, LV_ALIGN_TOP_MID, 0, 0);
    /* Fixed captions use one compact font instead of crossing the four large
       conversation-font fragments.  This keeps glyph metrics and bitmap
       decoding identical across the whole label. */
    lv_obj_t *caption_label = make_label(box, caption, &s_ui_font, COLOR_MUTED);
    lv_obj_set_style_transform_scale(caption_label, 282, 0);
    lv_obj_align(caption_label, LV_ALIGN_BOTTOM_MID, 0, 1);
    return value_label;
}

static void set_weekly_token_text(lv_obj_t *label, bool available, uint32_t tokens)
{
    if (!available) {
        lv_label_set_text(label, "--");
        return;
    }
    if (tokens < 1000) {
        lv_label_set_text_fmt(label, "%lu", (unsigned long)tokens);
        return;
    }
    static const char *units[] = {"k", "m", "b"};
    uint64_t divisor = 1000;
    unsigned unit = 0;
    /* Promote before rounding would produce 1000.0k or 1000.0m. Keep the
       numeric part within five characters, including its decimal point. */
    while (unit < 2 && (uint64_t)tokens * 10 + divisor / 2 >= divisor * 10000) {
        divisor *= 1000;
        unit++;
    }
    uint32_t tenths = ((uint64_t)tokens * 10 + divisor / 2) / divisor;
    lv_label_set_text_fmt(label, "%lu.%lu%s", (unsigned long)(tenths / 10),
                          (unsigned long)(tenths % 10), units[unit]);
}

static void make_reset_metric(lv_obj_t *parent, int x)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, 132, 56);
    lv_obj_set_pos(box, x, 346);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *value_row = lv_obj_create(box);
    lv_obj_remove_style_all(value_row);
    lv_obj_set_size(value_row, 132, 25);
    lv_obj_align(value_row, LV_ALIGN_TOP_MID, 4, 0);
    lv_obj_set_layout(value_row, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(value_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(value_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(value_row, 4, 0);
    lv_obj_remove_flag(value_row, LV_OBJ_FLAG_SCROLLABLE);

    s_reset_day = make_label(value_row, "08-18", &lv_font_montserrat_22, COLOR_TEXT);
    s_reset_time = make_label(value_row, "10:00", &lv_font_montserrat_18, COLOR_TEXT);
    lv_obj_t *caption = make_label(box, ui_tr("额度重置"), &s_ui_font, COLOR_MUTED);
    lv_obj_set_style_transform_scale(caption, 282, 0);
    lv_obj_align(caption, LV_ALIGN_BOTTOM_MID, 0, 1);
}

/* 页面顺序（本定制版）：
 * 0 = Dotii 表情（首页，恒显示，不可关闭）
 * 1 = Codex 额度（单页，详情页不再显示）
 * 2 = 久坐提醒（设置与倒计时）
 * 3 = 自定义
 * Bambu 代码保留编译但不再占页位。
 * 可见性由设备本地设置控制（NVS "display_ui" 命名空间），
 * 后台的模块开关只影响数据采集，不再决定页面出现与否。 */

static bool page_enabled(uint8_t page)
{
    /* 表情页是首页，永远可用：不依赖任何开关，否则一旦配置缺失
       首页就会被踢到别的页，观感上像是"固件没刷成功"。 */
    if (page == 0) return true;
    if (page == 1) return s_page_codex_visible;
    if (page == 2) return s_page_reminder_visible;
    if (page == 3) return s_page_custom_visible;
    return false;
}

static lv_obj_t *page_screen(uint8_t page)
{
    if (page == 0) return s_dotii;
    if (page == 1) return s_snapshot.codex_ui_dual_limit ? s_plus_main : s_main;
    if (page == 2) return s_reminder_setup;
    if (page == 3) return s_custom;
    return s_dotii;
}

/* 反查某块屏属于第几页；覆盖页返回 -1。 */
static int page_index_of_screen(lv_obj_t *screen)
{
    if (screen == NULL) return -1;
    /* 时钟是表情页的另一种显示，仍按第 0 页处理：左右滑、返回、页点都对得上。 */
    if (screen == s_clock) return 0;
    for (uint8_t page = 0; page < PAGE_COUNT; ++page) {
        if (page_screen(page) == screen) return page;
    }
    return -1;
}

static lv_obj_t *first_enabled_screen(void)
{
    for (uint8_t page = 0; page < PAGE_COUNT; ++page) {
        if (page_enabled(page)) return page_screen(page);
    }
    return page_screen(0);
}

static bool screen_enabled(lv_obj_t *screen)
{
    if (screen == s_reminder) return s_reminder_visible;
    if (screen == s_dotii) return true;
    if (screen == s_main || screen == s_plus_main) return page_enabled(1);
    /* 任务详情页按需求不再显示，保留代码但永不参与导航。 */
    if (screen == s_detail) return false;
    if (screen == s_reminder_setup) return page_enabled(2);
    if (screen == s_custom) return page_enabled(3);
    if (screen == s_bambu_main || screen == s_bambu_detail) return false;
    return true;
}

static lv_obj_t *enabled_return_screen(lv_obj_t *screen)
{
    /* Codex 主屏/副屏返回自身页（现为第 1 页），不能再用硬编码的 0。 */
    if (screen == s_main || screen == s_plus_main) return page_screen(1);
    return screen != NULL && screen_enabled(screen) ? screen : first_enabled_screen();
}

static void update_page_dots(void)
{
    /* 页面顺序已改为 表情 / WorkBuddy / 自定义，高亮色跟随新顺序。 */
    /* 页点阵配色跟随页面：表情 / Codex / 久坐提醒 / 自定义。 */
    static const uint32_t active_colors[PAGE_COUNT] = {COLOR_CYAN, COLOR_BLUE, COLOR_WARNING, COLOR_GREEN};
    for (uint8_t row = 0; row < PAGE_COUNT; ++row) {
        int total_width = 0;
        uint8_t count = 0;
        for (uint8_t page = 0; page < PAGE_COUNT; ++page) {
            if (!page_enabled(page)) continue;
            total_width += page == row ? 16 : 5;
            count++;
        }
        if (count > 1) total_width += (count - 1) * 8;
        int cursor = -total_width / 2;
        for (uint8_t page = 0; page < PAGE_COUNT; ++page) {
            lv_obj_t *dot = s_page_dots[row][page];
            if (dot == NULL) continue;
            if (!page_enabled(page)) {
                lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
                continue;
            }
            lv_obj_remove_flag(dot, LV_OBJ_FLAG_HIDDEN);
            int width = page == row ? 16 : 5;
            lv_obj_set_size(dot, width, 5);
            lv_obj_set_style_bg_color(dot, color(page == row ? active_colors[row] : 0x59605E), 0);
            lv_obj_set_style_radius(dot, page == row ? 3 : LV_RADIUS_CIRCLE, 0);
            lv_obj_align(dot, LV_ALIGN_BOTTOM_MID, cursor + width / 2, -29);
            cursor += width + 8;
        }
    }
}

static void make_page_dots(lv_obj_t *parent, uint8_t active_page)
{
    for (uint8_t page = 0; page < PAGE_COUNT; ++page) {
        lv_obj_t *dot = lv_obj_create(parent);
        lv_obj_remove_style_all(dot);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
        s_page_dots[active_page][page] = dot;
    }
    update_page_dots();
}

static void build_main(void)
{
    /* Waveshare's known-good LVGL demo builds directly on the display's
       current active screen.  Reusing it also guarantees that the first
       complete invalidation belongs to the screen attached by the BSP. */
    s_main = lv_screen_active();
    lv_obj_clean(s_main);
    set_screen_background(s_main);
    add_activity_event(s_main);

    s_main_content = lv_obj_create(s_main);
    lv_obj_remove_style_all(s_main_content);
    lv_obj_set_size(s_main_content, SCREEN_SIZE, SCREEN_SIZE);
    lv_obj_center(s_main_content);
    lv_obj_remove_flag(s_main_content, LV_OBJ_FLAG_SCROLLABLE);

    s_main_arc = lv_arc_create(s_main_content);
    lv_obj_set_size(s_main_arc, SCREEN_SIZE, SCREEN_SIZE);
    lv_obj_center(s_main_arc);
    lv_arc_set_range(s_main_arc, 0, 100);
    lv_arc_set_value(s_main_arc, 68);
    lv_arc_set_bg_angles(s_main_arc, 140, 400);
    lv_obj_set_style_arc_width(s_main_arc, 26, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_main_arc, color(0x232928), LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_main_arc, 26, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_main_arc, color(COLOR_BLUE), LV_PART_INDICATOR);
    lv_obj_remove_style(s_main_arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(s_main_arc, LV_OBJ_FLAG_CLICKABLE);

    /* 这一页读的是 DeepSeek Harness 的状态（bridge --source dsh）。
       "DeepSeek Harness" 在 28px 下宽 272px，而顶部 y=48 处圆屏只剩约 283px，
       贴边太紧；换 22px 后是 214px，留出呼吸空间。 */
    lv_obj_t *title = make_label(s_main_content, "DeepSeek Harness", &lv_font_montserrat_22, COLOR_TEXT);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 54);
    s_time_main = make_label(s_main_content, "--:--", &lv_font_montserrat_20, COLOR_MUTED);
    lv_obj_align(s_time_main, LV_ALIGN_TOP_MID, 0, 82);

    lv_obj_t *kicker = make_label(s_main_content, ui_tr("周剩余"), &ui_font_chinese_semibold_24, COLOR_MUTED);
    lv_obj_align(kicker, LV_ALIGN_CENTER, 0, -82);
    s_percent = make_label(s_main_content, "68%", &ui_font_digits_64, COLOR_TEXT);
    lv_obj_set_style_transform_scale(s_percent, 282, 0);
    lv_obj_align(s_percent, LV_ALIGN_CENTER, 0, -19);

    s_status_pill = lv_obj_create(s_main_content);
    lv_obj_set_size(s_status_pill, 138, 48);
    lv_obj_set_style_radius(s_status_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_status_pill, color(0x152A42), 0);
    lv_obj_set_style_bg_opa(s_status_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_status_pill, 0, 0);
    lv_obj_set_style_pad_hor(s_status_pill, 6, 0);
    lv_obj_set_style_pad_ver(s_status_pill, 0, 0);
    lv_obj_set_style_pad_column(s_status_pill, 4, 0);
    lv_obj_set_layout(s_status_pill, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(s_status_pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_status_pill, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(s_status_pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_status_pill, LV_OBJ_FLAG_CLICKABLE);
    s_status_dot = lv_obj_create(s_status_pill);
    lv_obj_remove_style_all(s_status_dot);
    lv_obj_set_size(s_status_dot, 14, 14);
    lv_obj_set_style_radius(s_status_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_status_dot, color(COLOR_GREEN), 0);
    lv_obj_set_style_bg_opa(s_status_dot, LV_OPA_COVER, 0);
    s_status = make_label(s_status_pill, ui_tr("工作中"), &s_ui_font, COLOR_GREEN);
    fit_status_pill(s_status_pill, s_status);
    lv_obj_set_style_text_align(s_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_transform_scale(s_status, 282, 0);
    lv_obj_set_style_text_outline_stroke_color(s_status, color(COLOR_GREEN), 0);
    lv_obj_set_style_text_outline_stroke_width(s_status, 2, 0);
    lv_obj_set_style_text_outline_stroke_opa(s_status, LV_OPA_COVER, 0);
    lv_obj_align(s_status_pill, LV_ALIGN_CENTER, 0, 52);

    s_weekly_tokens = make_metric(s_main_content, "18.4k", ui_tr("近7日 Token"), 92);
    make_reset_metric(s_main_content, 242);

    lv_obj_t *divider = lv_obj_create(s_main_content);
    lv_obj_remove_style_all(divider);
    lv_obj_set_size(divider, 1, 48);
    lv_obj_set_style_bg_color(divider, color(0x38403E), 0);
    lv_obj_set_style_bg_opa(divider, LV_OPA_COVER, 0);
    lv_obj_set_pos(divider, 233, 350);
    lv_obj_remove_flag(divider, LV_OBJ_FLAG_CLICKABLE);

    make_page_dots(s_main_content, 1);

    add_activity_event(s_main_content);
    lv_obj_add_event_cb(s_main, swipe_event, LV_EVENT_GESTURE, NULL);
}

static lv_obj_t *make_usage_arc(lv_obj_t *parent, int32_t start_angle,
                                int32_t end_angle, uint32_t accent)
{
    lv_obj_t *arc = lv_arc_create(parent);
    /* Match the classic Codex ring geometry exactly. */
    lv_obj_set_size(arc, SCREEN_SIZE, SCREEN_SIZE);
    lv_obj_center(arc);
    lv_arc_set_range(arc, 0, 100);
    lv_arc_set_value(arc, 0);
    lv_arc_set_bg_angles(arc, start_angle, end_angle);
    lv_obj_set_style_arc_width(arc, 26, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, color(0x222725), LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, 26, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, color(accent), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
    lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    return arc;
}

static void make_five_hour_title(lv_obj_t *parent, int32_t y)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, 180, 32);
    lv_obj_set_layout(row, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 0, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(row, LV_ALIGN_TOP_MID, 0, y);

    make_label(row, "5H", &lv_font_montserrat_22, COLOR_ORANGE);
    lv_obj_t *title_gap = lv_obj_create(row);
    lv_obj_remove_style_all(title_gap);
    lv_obj_set_size(title_gap, 2, 1);
    make_label(row, ui_tr("剩余"), &ui_font_chinese_semibold_24, COLOR_ORANGE);
}

static lv_obj_t *make_usage_reset_row(lv_obj_t *parent, int32_t y,
                                      lv_obj_t **weekday_label)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, 320, 28);
    lv_obj_set_layout(row, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 0, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(row, LV_ALIGN_TOP_MID, 0, y);

    if (weekday_label != NULL) {
        *weekday_label = make_label(row, "", &s_ui_font, COLOR_MUTED);
    }
    lv_obj_t *value = make_label(row, "--", &lv_font_montserrat_20, COLOR_MUTED);
    lv_obj_t *suffix_gap = lv_obj_create(row);
    lv_obj_remove_style_all(suffix_gap);
    lv_obj_set_size(suffix_gap, 6, 1);
    make_label(row, ui_tr("重置"), &s_ui_font, COLOR_MUTED);
    return value;
}

static void build_plus_main(void)
{
    s_plus_main = lv_obj_create(NULL);
    set_screen_background(s_plus_main);
    add_activity_event(s_plus_main);

    s_plus_five_arc = make_usage_arc(s_plus_main, 188, 352, COLOR_ORANGE);
    s_plus_weekly_arc = make_usage_arc(s_plus_main, 8, 172, COLOR_BLUE_USAGE);
    /* Anchor the blue indicator at the left endpoint. As the remaining value
     * falls, its right endpoint retreats from right to left. */
    lv_arc_set_mode(s_plus_weekly_arc, LV_ARC_MODE_REVERSE);

    make_five_hour_title(s_plus_main, 64);
    s_plus_five_percent = make_label(s_plus_main, "--", &ui_font_digits_64, COLOR_TEXT);
    lv_obj_set_style_transform_scale(s_plus_five_percent, 260, 0);
    lv_obj_align(s_plus_five_percent, LV_ALIGN_TOP_MID, 0, 104);
    s_plus_five_reset = make_usage_reset_row(s_plus_main, 166, NULL);

    s_plus_status_pill = lv_obj_create(s_plus_main);
    lv_obj_set_size(s_plus_status_pill, 224, 48);
    lv_obj_align(s_plus_status_pill, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_radius(s_plus_status_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_plus_status_pill, color(0x152A42), 0);
    lv_obj_set_style_bg_opa(s_plus_status_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_plus_status_pill, 0, 0);
    lv_obj_set_style_pad_all(s_plus_status_pill, 0, 0);
    lv_obj_remove_flag(s_plus_status_pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_plus_status_pill, LV_OBJ_FLAG_CLICKABLE);

    /* Font transforms do not participate in LVGL flex measurement.  Center a
       dedicated row, then apply the small optical corrections measured on the
       physical round display instead of centering the unscaled glyph boxes. */
    lv_obj_t *status_content = lv_obj_create(s_plus_status_pill);
    lv_obj_remove_style_all(status_content);
    lv_obj_set_size(status_content, 210, 40);
    lv_obj_align(status_content, LV_ALIGN_CENTER, -6, 0);
    lv_obj_set_style_pad_all(status_content, 0, 0);
    lv_obj_set_style_pad_column(status_content, 0, 0);
    lv_obj_set_layout(status_content, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(status_content, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(status_content, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    s_plus_time = make_label(status_content, "--:--", &s_ui_font, COLOR_TEXT);
    lv_obj_set_height(s_plus_time, 26);
    lv_obj_set_style_text_align(s_plus_time, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_transform_scale(s_plus_time, 310, 0);
    lv_obj_set_style_text_outline_stroke_color(s_plus_time, color(COLOR_TEXT), 0);
    lv_obj_set_style_text_outline_stroke_width(s_plus_time, 2, 0);
    lv_obj_set_style_text_outline_stroke_opa(s_plus_time, LV_OPA_COVER, 0);

    lv_obj_t *status_left_gap = lv_obj_create(status_content);
    lv_obj_remove_style_all(status_left_gap);
    lv_obj_set_size(status_left_gap, 10, 1);

    lv_obj_t *status_separator = make_label(status_content, "·", &s_ui_font,
                                            COLOR_MUTED);
    lv_obj_set_height(status_separator, 30);
    lv_obj_set_style_text_align(status_separator, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_transform_scale(status_separator, 460, 0);
    lv_obj_set_style_translate_y(status_separator, -4, 0);

    lv_obj_t *status_right_gap = lv_obj_create(status_content);
    lv_obj_remove_style_all(status_right_gap);
    lv_obj_set_size(status_right_gap, 12, 1);

    s_plus_status = make_label(status_content, ui_tr("工作中"), &s_ui_font, COLOR_GREEN);
    lv_obj_set_height(s_plus_status, 26);
    lv_obj_set_style_text_align(s_plus_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_transform_scale(s_plus_status, 310, 0);
    lv_obj_set_style_text_outline_stroke_color(s_plus_status, color(COLOR_GREEN), 0);
    lv_obj_set_style_text_outline_stroke_width(s_plus_status, 2, 0);
    lv_obj_set_style_text_outline_stroke_opa(s_plus_status, LV_OPA_COVER, 0);

    lv_obj_t *weekly_title = make_label(s_plus_main, ui_tr("周剩余"), &ui_font_chinese_semibold_24,
                                        COLOR_BLUE_USAGE);
    lv_obj_align(weekly_title, LV_ALIGN_TOP_MID, 0, 278);
    s_plus_weekly_percent = make_label(s_plus_main, "--", &ui_font_digits_64, COLOR_TEXT);
    lv_obj_set_style_transform_scale(s_plus_weekly_percent, 260, 0);
    lv_obj_align(s_plus_weekly_percent, LV_ALIGN_TOP_MID, 0, 318);
    s_plus_weekly_reset = make_usage_reset_row(s_plus_main, 378, &s_plus_weekly_reset_day);

    lv_obj_add_event_cb(s_plus_main, swipe_event, LV_EVENT_GESTURE, NULL);
}

static void set_usage_reset_text(lv_obj_t *label, const char *reset_date, bool time_only)
{
    if (reset_date == NULL || reset_date[0] == '\0') {
        lv_label_set_text(label, "--");
        return;
    }
    const char *value = reset_date;
    if (time_only) {
        const char *space = strchr(reset_date, ' ');
        if (space != NULL && space[1] != '\0') value = space + 1;
    }
    lv_label_set_text(label, value);
}

static void set_weekly_reset_text(lv_obj_t *day_label, lv_obj_t *time_label,
                                  const char *reset_date)
{
    if (reset_date == NULL || reset_date[0] == '\0') {
        lv_label_set_text(day_label, "--");
        lv_label_set_text(time_label, "");
        return;
    }

    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    if (sscanf(reset_date, "%d-%d %d:%d", &month, &day, &hour, &minute) != 4 ||
        month < 1 || month > 12 || day < 1 || day > 31 ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59) {
        lv_label_set_text(day_label, "--");
        lv_label_set_text(time_label, reset_date);
        return;
    }

    time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);
    if (local.tm_year < 120) {
        lv_label_set_text(day_label, "--");
    } else {
        struct tm reset = local;
        reset.tm_mon = month - 1;
        reset.tm_mday = day;
        reset.tm_hour = hour;
        reset.tm_min = minute;
        reset.tm_sec = 0;
        reset.tm_isdst = -1;
        time_t reset_at = mktime(&reset);
        double offset = difftime(reset_at, now);
        if (offset < -15552000.0) {
            reset.tm_year += 1;
            reset_at = mktime(&reset);
        } else if (offset > 15552000.0) {
            reset.tm_year -= 1;
            reset_at = mktime(&reset);
        }
        const char *const weekdays[] = {
            ui_tr("周日"), ui_tr("周一"), ui_tr("周二"), ui_tr("周三"), ui_tr("周四"), ui_tr("周五"), ui_tr("周六"),
        };
        struct tm reset_local;
        localtime_r(&reset_at, &reset_local);
        lv_label_set_text(day_label, weekdays[reset_local.tm_wday]);
    }

    char time_text[6];
    snprintf(time_text, sizeof(time_text), "%02d:%02d", hour, minute);
    lv_label_set_text(time_label, time_text);
}

static lv_obj_t *make_bubble(lv_obj_t *parent, const char *speaker, bool user)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *bubble = lv_obj_create(row);
    lv_obj_set_width(bubble, 334);
    lv_obj_set_height(bubble, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(bubble, 20, 0);
    lv_obj_set_style_bg_color(bubble, color(user ? 0x17283B : COLOR_SURFACE), 0);
    lv_obj_set_style_bg_opa(bubble, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bubble, user ? 0 : 1, 0);
    lv_obj_set_style_border_color(bubble, color(0x303735), 0);
    lv_obj_set_style_pad_all(bubble, 13, 0);
    lv_obj_set_flex_flow(bubble, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(bubble, 5, 0);
    lv_obj_t *who = make_label(bubble, speaker, &s_ui_font, user ? COLOR_BLUE : COLOR_TEXT);
    lv_obj_set_style_bg_color(who, color(user ? 0x17283B : COLOR_SURFACE), 0);
    lv_obj_set_style_bg_opa(who, LV_OPA_COVER, 0);
    if (!user) {
        s_assistant_speaker = who;
        s_assistant_bubble = bubble;
    }
    lv_obj_set_width(who, LV_PCT(100));
    lv_obj_t *message = make_label(bubble, "--", &ui_font_detail_20, user ? 0xD8EBFF : 0xD8E2DE);
    lv_obj_set_style_bg_color(message, color(user ? 0x17283B : COLOR_SURFACE), 0);
    lv_obj_set_style_bg_opa(message, LV_OPA_COVER, 0);
    lv_label_set_long_mode(message, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(message, LV_PCT(100));
    lv_obj_set_style_text_line_space(message, 3, 0);
    return message;
}

static bool update_assistant_messages(const char *text)
{
    const char *render_text = text != NULL && text[0] ? text : ui_tr("暂无 Codex 消息");
    if (s_rendered_conversation != NULL && strcmp(s_rendered_conversation, render_text) == 0) return false;
    size_t render_size = strlen(render_text) + 1;
    char *cache = heap_caps_realloc(s_rendered_conversation, render_size,
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (cache != NULL) {
        s_rendered_conversation = cache;
        memcpy(s_rendered_conversation, render_text, render_size);
    }

    while (lv_obj_get_child_count(s_assistant_bubble) > 1) {
        lv_obj_delete(lv_obj_get_child(s_assistant_bubble, 1));
    }

    const char *cursor = render_text;
    bool first = true;
    while (*cursor != '\0') {
        const char *separator = strchr(cursor, '\x1E');
        size_t length = separator != NULL ? (size_t)(separator - cursor) : strlen(cursor);
        if (!first) {
            lv_obj_t *line = lv_obj_create(s_assistant_bubble);
            lv_obj_remove_style_all(line);
            lv_obj_set_size(line, LV_PCT(100), 1);
            lv_obj_set_style_bg_color(line, color(0x44504C), 0);
            lv_obj_set_style_bg_opa(line, LV_OPA_70, 0);
            lv_obj_set_style_margin_top(line, 5, 0);
            lv_obj_set_style_margin_bottom(line, 5, 0);
            lv_obj_remove_flag(line, LV_OBJ_FLAG_SCROLLABLE);
        }
        lv_obj_t *message = make_label(s_assistant_bubble, "", &ui_font_detail_20, 0xD8E2DE);
        lv_obj_set_style_bg_color(message, color(COLOR_SURFACE), 0);
        lv_obj_set_style_bg_opa(message, LV_OPA_COVER, 0);
        lv_label_set_long_mode(message, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(message, LV_PCT(100));
        lv_obj_set_style_text_line_space(message, 3, 0);
        lv_label_set_text_fmt(message, "%.*s", (int)length, cursor);
        if (first) s_assistant_message = message;
        first = false;
        if (separator == NULL) break;
        cursor = separator + 1;
    }
    lv_obj_update_layout(s_detail_chat);
    lv_obj_invalidate(s_detail_chat);
    return true;
}

static void position_codex_detail(codex_task_status_t status)
{
    lv_obj_update_layout(s_detail_chat);
    if (status == CODEX_STATUS_WORKING || status == CODEX_STATUS_WAITING) {
        int32_t bottom = lv_obj_get_scroll_bottom(s_detail_chat);
        lv_obj_scroll_to_y(s_detail_chat, lv_obj_get_scroll_y(s_detail_chat) + bottom, LV_ANIM_OFF);
        return;
    }
    lv_obj_t *assistant_row = lv_obj_get_parent(s_assistant_bubble);
    lv_obj_scroll_to_y(s_detail_chat, lv_obj_get_y(assistant_row), LV_ANIM_OFF);
}

static void render_codex_detail(void)
{
    if (s_detail_task == NULL) return;
    codex_task_status_t previous_status = s_detail_task->status;
    codex_conversation_mode_t previous_mode = s_detail_task->conversation_mode;
    time_t previous_updated_at = s_detail_task->updated_at;
    s_detail_task_count = app_state_task_count();
    if (s_detail_task_count == 0) return;

    bool entering_detail = s_current != s_detail;
    if (s_detail_thread_id[0] != '\0') {
        for (size_t index = 0; index < s_detail_task_count; index++) {
            if (app_state_task_copy(index, s_detail_task) &&
                strcmp(s_detail_task->thread_id, s_detail_thread_id) == 0) {
                s_detail_task_index = index;
                break;
            }
        }
    }
    if (s_detail_task_index >= s_detail_task_count) s_detail_task_index = s_detail_task_count - 1;
    if (!app_state_task_copy(s_detail_task_index, s_detail_task)) return;
    bool thread_changed = strcmp(s_detail_thread_id, s_detail_task->thread_id) != 0;
    bool task_changed = previous_status != s_detail_task->status ||
                        previous_mode != s_detail_task->conversation_mode ||
                        previous_updated_at != s_detail_task->updated_at;
    strlcpy(s_detail_thread_id, s_detail_task->thread_id, sizeof(s_detail_thread_id));

    lv_label_set_text(s_detail_title, s_detail_task->title[0] ? s_detail_task->title : ui_tr("暂无任务"));
    lv_label_set_text_fmt(s_detail_meta, ui_tr("%s · %lu 分钟"),
                          app_state_status_text(s_detail_task->status),
                          (unsigned long)(s_detail_task->duration_seconds / 60));
    lv_label_set_text(s_user_message, s_detail_task->last_user_message != NULL &&
                      s_detail_task->last_user_message[0] ?
                      s_detail_task->last_user_message : ui_tr("暂无用户消息"));
    lv_label_set_text(s_assistant_speaker,
                      s_detail_task->conversation_mode == CODEX_CONVERSATION_PROGRESS ?
                          ui_tr("Codex 中间消息") :
                      s_detail_task->conversation_mode == CODEX_CONVERSATION_HISTORY ?
                          ui_tr("Codex 最终回复") : ui_tr("Codex 最终回复"));
    bool conversation_changed = update_assistant_messages(s_detail_task->conversation_text);
    if (entering_detail || thread_changed || task_changed || conversation_changed) {
        position_codex_detail(s_detail_task->status);
    }

    const char *task_numbers[] = {ui_tr("一"), ui_tr("二"), ui_tr("三"), ui_tr("四"), ui_tr("五"), ui_tr("六")};
    if (s_detail_task_count > 1) {
        lv_label_set_text_fmt(s_detail_footer, ui_tr("任务%s · %lu 消息"),
                              task_numbers[s_detail_task_index],
                              (unsigned long)s_detail_task->message_count);
    } else {
        lv_label_set_text_fmt(s_detail_footer, ui_tr("%lu 消息"),
                              (unsigned long)s_detail_task->message_count);
    }
    if (s_current == s_detail) lv_obj_invalidate(s_detail);
}

static void build_detail(void)
{
    s_detail = lv_obj_create(NULL);
    set_screen_background(s_detail);
    add_activity_event(s_detail);
    lv_obj_add_event_cb(s_detail, swipe_event, LV_EVENT_GESTURE, NULL);
    lv_obj_t *safe = make_safe(s_detail);

    s_time_detail = make_label(safe, "--:--", &lv_font_montserrat_16, COLOR_MUTED);
    lv_obj_align(s_time_detail, LV_ALIGN_TOP_MID, 0, -34);
    s_detail_title = make_centered_title(safe, ui_tr("DeepSeek Harness 状态"),
                                         &ui_font_detail_20, 336, 282, 1, 2);
    lv_label_set_long_mode(s_detail_title, LV_LABEL_LONG_DOT);
    lv_obj_set_style_bg_color(s_detail_title, color(COLOR_BG), 0);
    lv_obj_set_style_bg_opa(s_detail_title, LV_OPA_COVER, 0);
    s_detail_meta = make_label(s_detail, ui_tr("工作中 · 12 分钟"), &s_ui_font, COLOR_BLUE);
    lv_obj_set_style_bg_color(s_detail_meta, color(COLOR_BG), 0);
    lv_obj_set_style_bg_opa(s_detail_meta, LV_OPA_COVER, 0);
    lv_obj_align(s_detail_meta, LV_ALIGN_TOP_MID, 0, 24);

    s_detail_chat = lv_obj_create(safe);
    lv_obj_remove_style_all(s_detail_chat);
    lv_obj_set_size(s_detail_chat, 350, 324);
    lv_obj_set_style_bg_color(s_detail_chat, color(COLOR_BG), 0);
    lv_obj_set_style_bg_opa(s_detail_chat, LV_OPA_COVER, 0);
    lv_obj_align(s_detail_chat, LV_ALIGN_TOP_MID, 0, 40);
    lv_obj_set_flex_flow(s_detail_chat, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_detail_chat, 10, 0);
    lv_obj_add_flag(s_detail_chat, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_detail_chat, LV_DIR_VER);
    s_user_message = make_bubble(s_detail_chat, ui_tr("你"), true);
    s_assistant_message = make_bubble(s_detail_chat, "Codex", false);

    s_detail_footer = make_label(s_detail, ui_tr("12 消息"), &s_ui_font, COLOR_MUTED);
    lv_obj_set_style_bg_color(s_detail_footer, color(COLOR_BG), 0);
    lv_obj_set_style_bg_opa(s_detail_footer, LV_OPA_COVER, 0);
    /* Extend the clip box downward for Latin descenders. Compensate the
       bottom anchor by the same 4 px so the text origin/baseline stays put. */
    lv_obj_set_size(s_detail_footer, 260, 28);
    lv_obj_set_style_text_align(s_detail_footer, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(s_detail_footer, 2, 0);
    lv_obj_align(s_detail_footer, LV_ALIGN_BOTTOM_MID, 0, -10);
    register_page_scroll_target(s_detail, s_detail_chat);
}

static lv_obj_t *make_bambu_metric(lv_obj_t *parent, const char *caption, int x)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, 132, 56);
    lv_obj_set_pos(box, x, 346);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *value = make_label(box, "--", &lv_font_montserrat_22, COLOR_TEXT);
    lv_obj_set_width(value, 132);
    lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(value, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_t *label = make_label(box, caption, &s_ui_font, COLOR_MUTED);
    lv_obj_set_style_transform_scale(label, 282, 0);
    lv_obj_align(label, LV_ALIGN_BOTTOM_MID, 0, 1);
    return value;
}

static void build_bambu(void)
{
    s_bambu_main = lv_obj_create(NULL);
    set_screen_background(s_bambu_main);
    add_activity_event(s_bambu_main);
    lv_obj_add_event_cb(s_bambu_main, swipe_event, LV_EVENT_GESTURE, NULL);
    lv_obj_t *content = lv_obj_create(s_bambu_main);
    lv_obj_remove_style_all(content);
    lv_obj_set_size(content, SCREEN_SIZE, SCREEN_SIZE);
    lv_obj_center(content);
    lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(content, LV_OBJ_FLAG_CLICKABLE);

    s_bambu_arc = lv_arc_create(content);
    lv_obj_set_size(s_bambu_arc, SCREEN_SIZE, SCREEN_SIZE);
    lv_obj_center(s_bambu_arc);
    lv_arc_set_range(s_bambu_arc, 0, 100);
    lv_arc_set_value(s_bambu_arc, 0);
    lv_arc_set_bg_angles(s_bambu_arc, 140, 400);
    lv_obj_set_style_arc_width(s_bambu_arc, 26, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_bambu_arc, color(0x092A16), LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_bambu_arc, 26, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_bambu_arc, color(COLOR_BAMBU), LV_PART_INDICATOR);
    lv_obj_remove_style(s_bambu_arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(s_bambu_arc, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *title = make_label(content, "Bambu", &lv_font_montserrat_28, COLOR_TEXT);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 48);
    s_time_bambu_main = make_label(content, "--:--", &lv_font_montserrat_20, COLOR_MUTED);
    lv_obj_align(s_time_bambu_main, LV_ALIGN_TOP_MID, 0, 82);

    lv_obj_t *kicker = make_label(content, ui_tr("打印进度"), &ui_font_bambu_semibold_24, COLOR_MUTED);
    lv_obj_align(kicker, LV_ALIGN_CENTER, 0, -82);
    s_bambu_percent = make_label(content, "--", &ui_font_digits_64, COLOR_TEXT);
    lv_obj_set_style_transform_scale(s_bambu_percent, 282, 0);
    lv_obj_align(s_bambu_percent, LV_ALIGN_CENTER, 0, -19);

    s_bambu_status_pill = lv_obj_create(content);
    lv_obj_set_size(s_bambu_status_pill, 138, 48);
    lv_obj_set_style_radius(s_bambu_status_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_bambu_status_pill, color(0x082913), 0);
    lv_obj_set_style_bg_opa(s_bambu_status_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_bambu_status_pill, 0, 0);
    lv_obj_set_style_pad_hor(s_bambu_status_pill, 6, 0);
    lv_obj_set_style_pad_ver(s_bambu_status_pill, 0, 0);
    lv_obj_set_style_pad_column(s_bambu_status_pill, 4, 0);
    lv_obj_set_layout(s_bambu_status_pill, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(s_bambu_status_pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_bambu_status_pill, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(s_bambu_status_pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_bambu_status_pill, LV_OBJ_FLAG_CLICKABLE);
    s_bambu_status_dot = lv_obj_create(s_bambu_status_pill);
    lv_obj_remove_style_all(s_bambu_status_dot);
    lv_obj_set_size(s_bambu_status_dot, 14, 14);
    lv_obj_set_style_radius(s_bambu_status_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_bambu_status_dot, color(COLOR_BAMBU), 0);
    lv_obj_set_style_bg_opa(s_bambu_status_dot, LV_OPA_COVER, 0);
    s_bambu_status = make_label(s_bambu_status_pill, ui_tr("离线"), &s_ui_font, COLOR_BAMBU);
    fit_status_pill(s_bambu_status_pill, s_bambu_status);
    lv_obj_set_style_text_align(s_bambu_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_transform_scale(s_bambu_status, 282, 0);
    lv_obj_set_style_text_outline_stroke_color(s_bambu_status, color(COLOR_BAMBU), 0);
    lv_obj_set_style_text_outline_stroke_width(s_bambu_status, 2, 0);
    lv_obj_set_style_text_outline_stroke_opa(s_bambu_status, LV_OPA_COVER, 0);
    lv_obj_align(s_bambu_status_pill, LV_ALIGN_CENTER, 0, 52);

    s_bambu_remaining = make_bambu_metric(content, ui_tr("剩余时间"), 92);
    s_bambu_finish = make_bambu_metric(content, ui_tr("预计完成"), 242);

    lv_obj_t *divider = lv_obj_create(content);
    lv_obj_remove_style_all(divider);
    lv_obj_set_size(divider, 1, 48);
    lv_obj_set_style_bg_color(divider, color(0x38403E), 0);
    lv_obj_set_style_bg_opa(divider, LV_OPA_COVER, 0);
    lv_obj_set_pos(divider, 233, 350);
    lv_obj_remove_flag(divider, LV_OBJ_FLAG_CLICKABLE);

    make_page_dots(content, 1);

    s_bambu_detail = lv_obj_create(NULL);
    set_screen_background(s_bambu_detail);
    add_activity_event(s_bambu_detail);
    lv_obj_add_event_cb(s_bambu_detail, swipe_event, LV_EVENT_GESTURE, NULL);
    lv_obj_t *safe = make_safe(s_bambu_detail);
    s_time_bambu_detail = make_label(safe, "--:--", &lv_font_montserrat_16, COLOR_MUTED);
    lv_obj_align(s_time_bambu_detail, LV_ALIGN_TOP_MID, 0, -34);
    /* The title intentionally extends above the 358 px layout box. Keep it on
     * the full-screen layer so the safe container cannot clip its top edge. */
    make_centered_title(s_bambu_detail, ui_tr("打印详情"), &ui_font_bambu_semibold_24, 336, 256, 1, 58);

    lv_obj_t *camera_box = lv_obj_create(safe);
    lv_obj_set_size(camera_box, 350, 197);
    lv_obj_align(camera_box, LV_ALIGN_TOP_MID, 0, 42);
    lv_obj_set_style_radius(camera_box, 18, 0);
    lv_obj_set_style_clip_corner(camera_box, true, 0);
    lv_obj_set_style_bg_color(camera_box, color(0x0A0F0D), 0);
    lv_obj_set_style_border_width(camera_box, 1, 0);
    lv_obj_set_style_border_color(camera_box, color(COLOR_BAMBU), 0);
    lv_obj_set_style_border_opa(camera_box, LV_OPA_40, 0);
    lv_obj_set_style_pad_all(camera_box, 0, 0);
    lv_obj_remove_flag(camera_box, LV_OBJ_FLAG_SCROLLABLE);
    s_bambu_camera = lv_image_create(camera_box);
    lv_image_set_scale(s_bambu_camera, 280);
    lv_obj_center(s_bambu_camera);
    lv_obj_add_flag(s_bambu_camera, LV_OBJ_FLAG_HIDDEN);
    s_bambu_camera_empty = make_label(camera_box, ui_tr("相机画面暂不可用"), &s_ui_font, COLOR_MUTED);
    lv_obj_set_style_transform_scale(s_bambu_camera_empty, 282, 0);
    lv_obj_set_style_transform_pivot_x(s_bambu_camera_empty, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(s_bambu_camera_empty, lv_pct(50), 0);
    lv_obj_center(s_bambu_camera_empty);

    s_bambu_filename = make_label(s_bambu_detail, "--", &ui_font_detail_20, COLOR_TEXT);
    lv_obj_set_size(s_bambu_filename, 300, 32);
    lv_obj_set_style_transform_scale(s_bambu_filename, 307, 0);
    lv_obj_set_style_transform_pivot_x(s_bambu_filename, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(s_bambu_filename, lv_pct(50), 0);
    lv_label_set_long_mode(s_bambu_filename, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(s_bambu_filename, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_bambu_filename, LV_ALIGN_TOP_MID, 0, 310);

    /* Keep lower rows on the screen layer: the centered safe box ends at
       y=412 and would clip their descenders after moving the content down. */
    s_bambu_filament = make_label(s_bambu_detail, ui_tr("耗材 --"), &s_ui_font, COLOR_MUTED);
    lv_obj_set_size(s_bambu_filament, 300, 28);
    lv_label_set_long_mode(s_bambu_filament, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(s_bambu_filament, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_transform_scale(s_bambu_filament, 282, 0);
    lv_obj_set_style_transform_pivot_x(s_bambu_filament, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(s_bambu_filament, lv_pct(50), 0);
    lv_obj_align(s_bambu_filament, LV_ALIGN_TOP_MID, 0, 349);
    s_bambu_layer = make_label(s_bambu_detail, ui_tr("层数 --"), &s_ui_font, COLOR_MUTED);
    lv_obj_set_size(s_bambu_layer, 248, 28);
    lv_label_set_long_mode(s_bambu_layer, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(s_bambu_layer, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_transform_scale(s_bambu_layer, 282, 0);
    lv_obj_set_style_transform_pivot_x(s_bambu_layer, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(s_bambu_layer, lv_pct(50), 0);
    lv_obj_align(s_bambu_layer, LV_ALIGN_TOP_MID, 0, 388);
}

/* 新图自动跳出后，点任意位置才算看过：回表情页。 */
static void custom_touch_event(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_SHORT_CLICKED) return;
    if (!s_custom_autoshow || s_current != s_custom) return;
    /* 亮屏那一下的触摸只是唤醒，不算"看过了"。 */
    if (s_wake_touch_in_progress) return;
    s_custom_autoshow = false;
    s_activity_signal_tick = lv_tick_get();
    load_screen(s_dotii, false);
}

static void build_custom(void)
{
    s_custom = lv_obj_create(NULL);
    set_screen_background(s_custom);
    add_activity_event(s_custom);
    lv_obj_add_event_cb(s_custom, swipe_event, LV_EVENT_GESTURE, NULL);
    lv_obj_add_event_cb(s_custom, custom_touch_event, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_flag(s_custom, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *content = lv_obj_create(s_custom);
    lv_obj_remove_style_all(content);
    lv_obj_set_size(content, SCREEN_SIZE, SCREEN_SIZE);
    lv_obj_center(content);
    lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(content, LV_OBJ_FLAG_CLICKABLE);

    s_custom_image = lv_image_create(content);
    lv_obj_center(s_custom_image);
    lv_obj_add_flag(s_custom_image, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_custom_image, LV_OBJ_FLAG_CLICKABLE);

    /* GIF 动画：与静态图同层，GIF 可用时优先显示动画。 */
    s_custom_gif = lv_gif_create(content);
    /* RGB565 帧缓冲比 ARGB8888 省一半 PSRAM；循环次数设成极大值，
       文件自身 loop=1（只播一次）也能一直循环。 */
    lv_gif_set_color_format(s_custom_gif, LV_COLOR_FORMAT_RGB565);
    lv_gif_set_loop_count(s_custom_gif, 0x7FFFFFFF);
    lv_obj_center(s_custom_gif);
    lv_obj_add_flag(s_custom_gif, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_custom_gif, LV_OBJ_FLAG_CLICKABLE);

    s_custom_ring = lv_arc_create(content);
    lv_obj_set_size(s_custom_ring, SCREEN_SIZE, SCREEN_SIZE);
    lv_obj_center(s_custom_ring);
    lv_arc_set_range(s_custom_ring, 0, 100);
    lv_arc_set_value(s_custom_ring, 100);
    lv_arc_set_bg_angles(s_custom_ring, 0, 360);
    lv_obj_set_style_arc_width(s_custom_ring, 26, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_custom_ring, color(0x2B2D28), LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_custom_ring, 26, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_custom_ring, color(COLOR_WARNING), LV_PART_INDICATOR);
    lv_obj_remove_style(s_custom_ring, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(s_custom_ring, LV_OBJ_FLAG_CLICKABLE);

    s_custom_title = make_label(content, ui_tr("我的页面"), &ui_font_detail_20, COLOR_MUTED);
    lv_label_set_long_mode(s_custom_title, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_custom_title, 280);
    lv_obj_set_style_text_align(s_custom_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_custom_title, LV_ALIGN_TOP_MID, 0, 54);

    s_custom_value = make_label(content, ui_tr("你好，Dotii"), &ui_font_detail_20, COLOR_WARNING);
    lv_label_set_long_mode(s_custom_value, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_custom_value, 304);
    lv_obj_set_style_text_align(s_custom_value, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_custom_value, LV_ALIGN_CENTER, 0, -52);

    s_custom_body = make_label(content, ui_tr("在电脑端编辑内容，保存后会自动同步到设备。"), &ui_font_detail_20, 0xC6D0CC);
    lv_label_set_long_mode(s_custom_body, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_custom_body, 300);
    lv_obj_set_style_text_align(s_custom_body, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_custom_body, LV_ALIGN_CENTER, 0, 32);

    s_custom_footer = make_label(content, ui_tr("自定义内容"), &ui_font_detail_20, COLOR_MUTED);
    lv_label_set_long_mode(s_custom_footer, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_custom_footer, 270);
    lv_obj_set_style_text_align(s_custom_footer, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_custom_footer, LV_ALIGN_BOTTOM_MID, 0, -54);

    /* The custom page is designed as a clean ambient canvas and intentionally
       does not show navigation dots. */
}

static lv_obj_t *make_dotii_part(lv_obj_t *parent, int width, int height,
                                 int x, int y, uint32_t part_color)
{
    lv_obj_t *part = lv_obj_create(parent);
    lv_obj_remove_style_all(part);
    lv_obj_set_size(part, width, height);
    lv_obj_align(part, LV_ALIGN_CENTER, x, y);
    lv_obj_set_style_radius(part, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(part, color(part_color), 0);
    lv_obj_set_style_bg_opa(part, LV_OPA_COVER, 0);
    lv_obj_remove_flag(part, LV_OBJ_FLAG_CLICKABLE);
    return part;
}

static uint32_t dotii_expression_duration(dotii_expression_t expression)
{
    if (expression < 0 || expression >= DOTII_EXPRESSION_COUNT) return 800;
    uint32_t duration = s_snapshot.dotii_expression_durations_ms[expression];
    return duration >= 800 && duration <= 10000 ? duration : 800;
}

static bool dotii_touch_active(void)
{
    return s_dotii_touch_started != 0 &&
           lv_tick_elaps(s_dotii_touch_started) <
               dotii_expression_duration(s_snapshot.dotii_touch_expression);
}

static uint32_t dotii_blink_cycle_position(void)
{
    const uint32_t duration = dotii_expression_duration(s_snapshot.dotii_blink_expression);
    return lv_tick_get() % (6000U + duration);
}

static bool dotii_business_animation_active(void)
{
    if (!s_snapshot.dotii_state_assigned || s_snapshot.dotii_base_idle) return false;
    if (s_snapshot.dotii_state_duration_ms == 0) return true;
    return s_dotii_state_seen &&
           lv_tick_elaps(s_dotii_state_started) < s_snapshot.dotii_state_duration_ms;
}

static bool dotii_idle_fallback_active(void)
{
    return s_snapshot.dotii_base_idle || !dotii_business_animation_active();
}

/* 只有"没在干活"的时候才允许切时钟：真正的空闲，或者压根没连上管理中心。
   工作中 / 等待操作 / 已完成 / 失败都要留在表情页，让状态一直看得见。 */
static bool dotii_clock_allowed(void)
{
    return s_snapshot.dotii_base_idle ||
           s_snapshot.dotii_expression == DOTII_EXPRESSION_CONNECTING;
}

/* 位图表情直接显示烘焙好的画面，不参与几何图元渲染。 */
static int dotii_face_index(dotii_expression_t expression)
{
    switch (expression) {
    case DOTII_EXPRESSION_FACE_SMILE: return DOTII_FACE_SMILE;
    case DOTII_EXPRESSION_FACE_WINK: return DOTII_FACE_WINK;
    case DOTII_EXPRESSION_FACE_COZY: return DOTII_FACE_COZY;
    case DOTII_EXPRESSION_FACE_SPARKLE: return DOTII_FACE_SPARKLE;
    default: return -1;
    }
}

static dotii_expression_t active_dotii_expression(void)
{
    if (dotii_touch_active()) {
        return s_snapshot.dotii_touch_expression;
    }
    if (dotii_idle_fallback_active()) {
        if (lv_tick_elaps(s_last_activity) > 60000) return s_snapshot.dotii_long_idle_expression;
        if (dotii_blink_cycle_position() >= 6000U) return s_snapshot.dotii_blink_expression;
        /* 待机基础脸完全由管理中心下发的分配决定（快照里的 dotii_expression，
           对应后台「表情页」里给"空闲"挑的那个表情）。固件不再硬编码某一张脸。 */
        return s_snapshot.dotii_expression;
    }
    return s_snapshot.dotii_expression;
}

static void set_dotii_part(lv_obj_t *part, int width, int height, int x, int y,
                           uint32_t part_color, lv_opa_t opacity)
{
    /* Keep every expression in the same visual system while making the face
       occupy more of the 466 px round display. Scale dimensions and offsets
       together so animated accents retain their spacing and stay centered. */
    const int scale_num = 6;
    const int scale_den = 5;
    width = (width * scale_num + scale_den / 2) / scale_den;
    height = (height * scale_num + scale_den / 2) / scale_den;
    x = x >= 0 ? (x * scale_num + scale_den / 2) / scale_den :
                 -((-x * scale_num + scale_den / 2) / scale_den);
    y = y >= 0 ? (y * scale_num + scale_den / 2) / scale_den :
                 -((-y * scale_num + scale_den / 2) / scale_den);
    lv_obj_remove_flag(part, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_size(part, width, height);
    lv_obj_align(part, LV_ALIGN_CENTER, x, y);
    lv_obj_set_style_bg_color(part, color(part_color), 0);
    lv_obj_set_style_bg_opa(part, opacity, 0);
}

/* 弧线图元（微笑/大笑的眼睛与嘴）：lv_arc 的角度以 3 点钟为 0 顺时针增长，
   因此"∩"形取 225..315，"∪"形取 30..150。尺寸与偏移走与 set_dotii_part
   相同的 1.2 倍放大，保证和矩形图元比例一致。 */
/* 心形 = 左右两个圆 + 一个旋转 45 度的方块。index 0 为左眼、1 为右眼。
   尺寸按"圆半径 = 方块边长的一半"这一标准比例配，圆的肩部正好压住方块的
   棱角，不留突起。 */
static void set_dotii_heart(int index, int center_x, int center_y, int bob, uint32_t heart_color)
{
    set_dotii_part(s_dotii_heart_lobe[index * 2], 36, 36,
                   center_x - 14, center_y - 13 + bob, heart_color, LV_OPA_COVER);
    set_dotii_part(s_dotii_heart_lobe[index * 2 + 1], 36, 36,
                   center_x + 14, center_y - 13 + bob, heart_color, LV_OPA_COVER);
    set_dotii_part(s_dotii_heart_body[index], 38, 38,
                   center_x, center_y + bob, heart_color, LV_OPA_COVER);
}

static void hide_dotii_cute_parts(void)
{
    for (int index = 0; index < 4; ++index) lv_obj_add_flag(s_dotii_heart_lobe[index], LV_OBJ_FLAG_HIDDEN);
    for (int index = 0; index < 2; ++index) {
        lv_obj_add_flag(s_dotii_heart_body[index], LV_OBJ_FLAG_HIDDEN);
    }
}

static void render_dotii_expression(void)
{
    if (s_dotii == NULL) return;
    const uint32_t warm = 0xF4EAD2;
    const uint32_t amber = 0xF2C66D;
    const uint32_t cyan = 0x55D8D0;
    const uint32_t coral = 0xFF827A;
    const dotii_expression_t expression = active_dotii_expression();
    uint32_t elapsed = lv_tick_get();
    if (dotii_touch_active() && expression == s_snapshot.dotii_touch_expression) {
        elapsed = lv_tick_elaps(s_dotii_touch_started);
    } else if (dotii_idle_fallback_active() &&
               lv_tick_elaps(s_last_activity) <= 60000 &&
               expression == s_snapshot.dotii_blink_expression &&
               dotii_blink_cycle_position() >= 6000U) {
        elapsed = dotii_blink_cycle_position() - 6000U;
    } else if (dotii_business_animation_active() && s_dotii_state_seen) {
        elapsed = lv_tick_elaps(s_dotii_state_started);
    }
    const uint32_t duration = dotii_expression_duration(expression);
    const uint32_t phase = ((elapsed % duration) * 8U) / duration;

    const int face_index = dotii_face_index(expression);
    if (face_index >= 0 && s_dotii_face != NULL) {
        /* 位图表情：藏掉所有几何图元，只显示图片。 */
        lv_obj_add_flag(s_dotii_left_eye, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_dotii_right_eye, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_dotii_mouth, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_dotii_accent_left, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_dotii_accent_right, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_dotii_accent_center, LV_OBJ_FLAG_HIDDEN);
        hide_dotii_cute_parts();
        lv_image_set_src(s_dotii_face, dotii_face_assets[face_index].image);
        lv_obj_align(s_dotii_face, LV_ALIGN_CENTER,
                     dotii_face_assets[face_index].x, dotii_face_assets[face_index].y);
        lv_obj_remove_flag(s_dotii_face, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (s_dotii_face != NULL) lv_obj_add_flag(s_dotii_face, LV_OBJ_FLAG_HIDDEN);

    lv_obj_add_flag(s_dotii_accent_left, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_dotii_accent_right, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_dotii_accent_center, LV_OBJ_FLAG_HIDDEN);
    hide_dotii_cute_parts();
    set_dotii_part(s_dotii_left_eye, 52, 72, -78, -30, warm, LV_OPA_COVER);
    set_dotii_part(s_dotii_right_eye, 52, 72, 78, -30, warm, LV_OPA_COVER);
    set_dotii_part(s_dotii_mouth, 56, 12, 0, 70, warm, LV_OPA_COVER);

    switch (expression) {
    case DOTII_EXPRESSION_BLINK: {
        const int eye_height = phase == 2 || phase == 3 ? 7 :
                               phase == 1 || phase == 4 ? 24 : 66;
        set_dotii_part(s_dotii_left_eye, 58, eye_height, -78, -26, warm, LV_OPA_COVER);
        set_dotii_part(s_dotii_right_eye, 58, eye_height, 78, -26, warm, LV_OPA_COVER);
        break;
    }
    case DOTII_EXPRESSION_CURIOUS: {
        const int curious = phase < 4 ? (int)phase : (int)(8 - phase);
        set_dotii_part(s_dotii_left_eye, 62, 82, -76, -34, warm, LV_OPA_COVER);
        set_dotii_part(s_dotii_right_eye, 46, 62, 82, -26, warm, LV_OPA_COVER);
        set_dotii_part(s_dotii_mouth, 20 + curious, 20 + curious, 8, 70,
                       amber, LV_OPA_COVER);
        break;
    }
    case DOTII_EXPRESSION_SLEEPY_YAWN: {
        const int yawn = phase < 4 ? (int)phase * 3 : (int)(8 - phase) * 3;
        set_dotii_part(s_dotii_left_eye, 68, 10, -76, -18, warm, LV_OPA_COVER);
        set_dotii_part(s_dotii_right_eye, 68, 10, 76, -18, warm, LV_OPA_COVER);
        set_dotii_part(s_dotii_mouth, 26 + yawn, 26 + yawn, 0, 72, amber, LV_OPA_COVER);
        break;
    }
    case DOTII_EXPRESSION_TOUCH_RESPONSE: {
        /* Keep the original tall-eye/cyan-dot character, but make the response
           visibly animate from the first short-click frame. */
        const int pulse = phase < 4 ? (int)phase * 4 : (int)(8 - phase) * 4;
        const int spread = phase < 4 ? (int)phase * 3 : (int)(8 - phase) * 3;
        set_dotii_part(s_dotii_left_eye, 62 + pulse / 2, 80 + pulse, -76, -34, warm, LV_OPA_COVER);
        set_dotii_part(s_dotii_right_eye, 62 + pulse / 2, 80 + pulse, 76, -34, warm, LV_OPA_COVER);
        set_dotii_part(s_dotii_mouth, 30 + pulse, 16 + pulse / 2, 0, 76, cyan, LV_OPA_COVER);
        set_dotii_part(s_dotii_accent_left, 13, 13, -120 - spread, 52, cyan, LV_OPA_COVER);
        set_dotii_part(s_dotii_accent_right, 13, 13, 120 + spread, 52, cyan, LV_OPA_COVER);
        break;
    }
    case DOTII_EXPRESSION_CONNECTING: {
        const lv_opa_t left_opacity = phase < 4 ? LV_OPA_COVER : (lv_opa_t)110;
        const lv_opa_t right_opacity = phase < 4 ? (lv_opa_t)110 : LV_OPA_COVER;
        set_dotii_part(s_dotii_left_eye, 48, 64, -76, -28, cyan, left_opacity);
        set_dotii_part(s_dotii_right_eye, 48, 64, 76, -28, cyan, right_opacity);
        set_dotii_part(s_dotii_accent_center, 10, 10, (int)phase * 22 - 77, 88, cyan, LV_OPA_COVER);
        break;
    }
    case DOTII_EXPRESSION_WORKING: {
        const int shift = phase < 4 ? (int)phase * 4 : (int)(8 - phase) * 4;
        set_dotii_part(s_dotii_left_eye, 48, 68, -86 + shift, -30, warm, LV_OPA_COVER);
        set_dotii_part(s_dotii_right_eye, 48, 68, 70 + shift, -30, warm, LV_OPA_COVER);
        set_dotii_part(s_dotii_mouth, 62, 10, 0, 72, cyan, LV_OPA_COVER);
        set_dotii_part(s_dotii_accent_right, 10, 10, 134, -82 + (int)phase * 7,
                       cyan, LV_OPA_COVER);
        break;
    }
    case DOTII_EXPRESSION_COMPLETE: {
        const int celebrate = phase < 4 ? (int)phase : (int)(8 - phase);
        set_dotii_part(s_dotii_left_eye, 68, 14, -76, -28, warm, LV_OPA_COVER);
        set_dotii_part(s_dotii_right_eye, 68, 14, 76, -28, warm, LV_OPA_COVER);
        set_dotii_part(s_dotii_mouth, 108 + celebrate, 20 + celebrate / 2,
                       0, 62, amber, LV_OPA_COVER);
        set_dotii_part(s_dotii_accent_left, 10 + celebrate, 10 + celebrate,
                       -132, -76, amber, LV_OPA_COVER);
        set_dotii_part(s_dotii_accent_right, 10 + celebrate, 10 + celebrate,
                       132, -76, cyan, LV_OPA_COVER);
        break;
    }
    case DOTII_EXPRESSION_FAILURE: {
        const int warning = phase < 4 ? (int)phase : (int)(8 - phase);
        set_dotii_part(s_dotii_left_eye, 58, 12, -76, -22, coral, LV_OPA_COVER);
        set_dotii_part(s_dotii_right_eye, 58, 12, 76, -22, coral, LV_OPA_COVER);
        set_dotii_part(s_dotii_mouth, 72, 12, 0, 80 + warning / 2,
                       coral, LV_OPA_COVER);
        set_dotii_part(s_dotii_accent_center, 10 + warning, 10 + warning,
                       0, 52, coral, LV_OPA_COVER);
        break;
    }
    case DOTII_EXPRESSION_IDLE_BREATH: {
        const int breath = phase < 4 ? (int)phase * 2 : (int)(8 - phase) * 2;
        set_dotii_part(s_dotii_left_eye, 52, 68 + breath, -78, -30, warm, LV_OPA_COVER);
        set_dotii_part(s_dotii_right_eye, 52, 68 + breath, 78, -30, warm, LV_OPA_COVER);
        break;
    }
    case DOTII_EXPRESSION_HEART_EYES: {
        /* 两颗心随相位上下轻跳，嘴是小圆点（呼吸式放大）。 */
        const int bob = phase < 4 ? (int)phase : (int)(8 - phase);
        const int mouth = 24 + bob / 2;
        set_dotii_heart(0, -65, -29, bob - 2, coral);
        set_dotii_heart(1, 65, -29, bob - 2, coral);
        set_dotii_part(s_dotii_mouth, mouth, mouth, 0, 63, amber, LV_OPA_COVER);
        set_dotii_part(s_dotii_accent_left, 12, 12, -136, -102 + bob, coral, LV_OPA_COVER);
        set_dotii_part(s_dotii_accent_right, 12, 12, 136, -102 + bob, cyan, LV_OPA_COVER);
        break;
    }
    default:
        break;
    }
}

static void dotii_touch_event(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_SHORT_CLICKED) return;
    if (s_ignore_next_dotii_click) {
        s_ignore_next_dotii_click = false;
        return;
    }
    if (s_wake_touch_in_progress) return;
    s_dotii_touch_started = lv_tick_get();
    if (s_dotii_touch_started == 0) s_dotii_touch_started = 1;
    /* 摸一下脸 = 有人在意它，60 秒空闲计时重来，别下一秒就被时钟顶掉。 */
    s_activity_signal_tick = s_dotii_touch_started;
    render_dotii_expression();
}

static void dotii_timer(lv_timer_t *timer)
{
    (void)timer;
    if (s_current == s_dotii && s_screen_on) render_dotii_expression();
}

static void build_dotii(void)
{
    s_dotii = lv_obj_create(NULL);
    set_screen_background(s_dotii);
    add_activity_event(s_dotii);
    lv_obj_add_event_cb(s_dotii, swipe_event, LV_EVENT_GESTURE, NULL);
    lv_obj_add_event_cb(s_dotii, dotii_touch_event, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_flag(s_dotii, LV_OBJ_FLAG_CLICKABLE);

    s_dotii_face = lv_image_create(s_dotii);
    lv_obj_remove_flag(s_dotii_face, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_dotii_face, LV_OBJ_FLAG_HIDDEN);
    lv_obj_center(s_dotii_face);

    s_dotii_left_eye = make_dotii_part(s_dotii, 52, 72, -78, -30, 0xF4EAD2);
    s_dotii_right_eye = make_dotii_part(s_dotii, 52, 72, 78, -30, 0xF4EAD2);
    s_dotii_mouth = make_dotii_part(s_dotii, 56, 12, 0, 70, 0xF4EAD2);
    s_dotii_accent_left = make_dotii_part(s_dotii, 12, 12, -132, 52, COLOR_CYAN);
    s_dotii_accent_right = make_dotii_part(s_dotii, 12, 12, 132, 52, COLOR_CYAN);
    s_dotii_accent_center = make_dotii_part(s_dotii, 12, 12, 0, 88, COLOR_CYAN);
    /* 可爱系表情的附加图元：全部预创建、靠显隐切换，不在运行时反复建对象。 */
    for (int index = 0; index < 2; ++index) {
        s_dotii_heart_lobe[index * 2] = make_dotii_part(s_dotii, 32, 32, 0, 0, 0xFF827A);
        s_dotii_heart_lobe[index * 2 + 1] = make_dotii_part(s_dotii, 32, 32, 0, 0, 0xFF827A);
        /* 心形下半部是绕自身中心旋转 45° 的方块；make_dotii_part 会强制
           圆角，所以这里单独建，把圆角清零。 */
        lv_obj_t *heart_body = lv_obj_create(s_dotii);
        lv_obj_remove_style_all(heart_body);
        lv_obj_set_size(heart_body, 44, 44);
        lv_obj_align(heart_body, LV_ALIGN_CENTER, 0, 0);
        lv_obj_set_style_radius(heart_body, 0, 0);
        lv_obj_set_style_bg_color(heart_body, color(0xFF827A), 0);
        lv_obj_set_style_bg_opa(heart_body, LV_OPA_COVER, 0);
        lv_obj_remove_flag(heart_body, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_transform_rotation(heart_body, 450, 0);
        s_dotii_heart_body[index] = heart_body;
    }
    /* 本定制版把表情页提升为首页：原设计作为沉浸页不显示导航点，但首页
       必须让用户看见还有其他页面可切，因此恢复导航点。 */
    make_page_dots(s_dotii, 0);
    render_dotii_expression();
}

/* ---- 空闲时钟（本定制版新增）-----------------------------------------
 * 表情页超过 60 秒没有任何外部状态变化，就换成时钟显示；状态一变立刻切回表情。
 * 视觉来自资料库 rabbit-clock.html 的「奶油」主题，1:1 复刻：
 *   - 静态部分（奶油径向渐变、左上高光、边缘暗角、12 个刻度点、r=216 轨道环、
 *     兔兔本体）由 scripts/generate_clock_face.py 烘焙成一张 466×466 位图；
 *   - 秒弧交给 lv_arc，同样的半径和线宽，每秒 6°；
 *   - 时间用 Baloo 2 ExtraBold 93px（数字等宽），日期用 20px 中文字体。
 * 60 秒这个节奏刻意不给用户改，避免又多一个设置项。 */
#define CLOCK_ARC_RADIUS 219          /* 弧外沿半径：216 的环心 + 半个线宽 */
#define CLOCK_ARC_SIZE (CLOCK_ARC_RADIUS * 2)
#define CLOCK_ARC_WIDTH 6
#define CLOCK_ARC_COLOR 0xFF7A59      /* 参考页 --accent */
#define CLOCK_TIME_COLOR 0x3B3230     /* 参考页 --ink */
#define CLOCK_DATE_COLOR 0xA68F7C     /* 参考页 --muted */
/* 两行文字的顶边 = 基线 - (line_height - base_line)，取值来自生成字体的 lv_font_t */
#define CLOCK_TIME_TOP (CLOCK_TIME_BASELINE - (61 - 2))    /* ui_font_clock_93 */
#define CLOCK_DATE_TOP (CLOCK_DATE_BASELINE - (25 - 6))    /* ui_font_detail_20 */

/* ---- 星屑表盘：深色底 + 底部 1/5 彩色碎屑 + 七段点阵数字 -----------
 * 碎屑层画在 PSRAM 的 RGB565 canvas 上（直接写像素，不占 flash）。
 * 数字按位掉落：只有变化的位下坠、没入碎屑、溅起该位下方的颗粒，再从上方补位。
 * 每颗粒子记住 home 位置，落地即回原位，所以堆形永远不会变薄或留空档。
 * 缩略图复用同一套绘制，按比例缩小坐标，不额外烘焙位图。 */
#define SPARK_RGB(r, g, b) ((uint32_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
#define SPARK_INK SPARK_RGB(0xF7, 0xF9, 0xFB)
#define SPARK_BG SPARK_RGB(0x1B, 0x1D, 0x1E)
#define SPARK_GRAVITY 1950.0f
#define SPARK_DROP_OLD 0.40f
#define SPARK_SINK 0.10f
#define SPARK_DROP_NEW 0.42f
#define SPARK_SETTLE 0.18f
#define SPARK_TOTAL (SPARK_DROP_OLD + SPARK_SINK + SPARK_DROP_NEW + SPARK_SETTLE)
#define SPARK_AGITATION_MS 1900u
#define SPARK_TIME_TOP 118
#define SPARK_DIGIT_W 46
#define SPARK_DIGIT_H 82
#define SPARK_TIME_X 99              /* (466 - (222 + 46)) / 2 */
#define SPARK_COLON_X 120
static const int s_spark_slot_x[4] = {0, 60, 162, 222};
/* 视频里是奶油感彩纸屑：白、浅黄、粉、浅蓝、浅绿、橙、淡紫 */
static const uint32_t s_clock_spark_colors[] = {
    SPARK_RGB(0xF6, 0xF3, 0xEA), SPARK_RGB(0xF7, 0xE7, 0xA8),
    SPARK_RGB(0xF6, 0xC6, 0xA8), SPARK_RGB(0xF3, 0xB7, 0xC4),
    SPARK_RGB(0xBC, 0xD9, 0xF0), SPARK_RGB(0xBF, 0xE3, 0xC8),
    SPARK_RGB(0xF4, 0xA5, 0x8A), SPARK_RGB(0xE7, 0xD9, 0xF2),
};
/* 七段数码管：a 顶 / b 右上 / c 右下 / d 底 / e 左下 / f 左上 / g 中 */
static const char *const s_clock_spark_segments[] = {
    "abcdef", "bc", "abdeg", "abcdg", "bcfg",
    "acdfg", "acdefg", "abc", "abcdefg", "abcdfg",
};

static float spark_rand(void)
{
    return (float)(esp_random() % 10000u) / 10000.0f;
}

static float spark_pile_surf(float x)
{
    /* 堆顶相对坐标：基准 5，起伏 ±7，避免顶边成直线 */
    return 5.0f + sinf(x * 0.019f) * 4.0f + sinf(x * 0.0063f + 1.3f) * 3.0f;
}

static inline uint16_t *spark_px(uint8_t *buf, int w, int x, int y)
{
    if (x < 0 || y < 0 || x >= w || y >= w) return NULL;
    return (uint16_t *)(void *)(buf + ((size_t)y * (size_t)w + (size_t)x) * 2u);
}

static void spark_fill(uint8_t *buf, int w, int x, int y, int rw, int rh, uint32_t rgb)
{
    for (int yy = y; yy < y + rh; yy++) {
        for (int xx = x; xx < x + rw; xx++) {
            uint16_t *dst = spark_px(buf, w, xx, yy);
            if (dst != NULL) *dst = (uint16_t)rgb;
        }
    }
}

static void spark_blend(uint8_t *buf, int w, int x, int y, int rw, int rh,
                        uint32_t rgb, float alpha)
{
    if (alpha <= 0.01f) return;
    if (alpha > 1.0f) alpha = 1.0f;
    const uint32_t sr = (rgb >> 11) & 0x1Fu;
    const uint32_t sg = (rgb >> 5) & 0x3Fu;
    const uint32_t sb = rgb & 0x1Fu;
    for (int yy = y; yy < y + rh; yy++) {
        for (int xx = x; xx < x + rw; xx++) {
            uint16_t *dst = spark_px(buf, w, xx, yy);
            if (dst == NULL) continue;
            const uint32_t dr = (*dst >> 11) & 0x1Fu;
            const uint32_t dg = (*dst >> 5) & 0x3Fu;
            const uint32_t db = *dst & 0x1Fu;
            const uint32_t r = (uint32_t)((float)sr * alpha + (float)dr * (1.0f - alpha) + 0.5f);
            const uint32_t g = (uint32_t)((float)sg * alpha + (float)dg * (1.0f - alpha) + 0.5f);
            const uint32_t b = (uint32_t)((float)sb * alpha + (float)db * (1.0f - alpha) + 0.5f);
            *dst = (uint16_t)((r << 11) | (g << 5) | b);
        }
    }
}

static void spark_seed(void)
{
    s_clock_spark_count = 0;
    if (s_clock_sparks == NULL) return;

    const float step = 5.0f;
    for (int gy = 0; gy < CLOCK_SPARK_PILE_H / 5 + 3; gy++) {
        for (int gx = 0; gx * 5 < SCREEN_SIZE + 5; gx++) {
            if (s_clock_spark_count >= CLOCK_SPARK_MAX) break;
            const float x = (float)(gx * 5) + (spark_rand() - 0.5f) * step * 1.4f + step * 0.5f;
            const float y = spark_pile_surf(x) + (float)(gy * 5) +
                            (spark_rand() - 0.5f) * step * 1.4f;
            if (y > (float)CLOCK_SPARK_PILE_H + 4.0f) continue;
            clock_spark_particle_t *p = &s_clock_sparks[s_clock_spark_count++];
            p->x = p->hx = x;
            p->y = p->hy = y;
            p->vx = p->vy = 0.0f;
            p->size = (uint8_t)(2.2f + spark_rand() * 3.2f);
            p->color = (uint8_t)(esp_random() % 8u);
            p->rest = true;
        }
    }
    /* 表面再撒一层小的，盖住网格感、让顶边毛糙 */
    for (int i = 0; i < 330 && s_clock_spark_count < CLOCK_SPARK_MAX; i++) {
        const float x = spark_rand() * (float)SCREEN_SIZE;
        const float y = spark_pile_surf(x) - 2.0f - spark_rand() * 8.0f;
        clock_spark_particle_t *p = &s_clock_sparks[s_clock_spark_count++];
        p->x = p->hx = x;
        p->y = p->hy = y;
        p->vx = p->vy = 0.0f;
        p->size = (uint8_t)(1.8f + spark_rand() * 2.6f);
        p->color = (uint8_t)(esp_random() % 8u);
        p->rest = true;
    }
}

static void spark_physics(float dt)
{
    for (uint16_t i = 0; i < s_clock_spark_count; i++) {
        clock_spark_particle_t *p = &s_clock_sparks[i];
        if (p->rest) continue;
        p->vy += SPARK_GRAVITY * dt;
        p->x += p->vx * dt;
        p->y += p->vy * dt;
        if (p->x < 1.0f) { p->x = 1.0f; p->vx = -p->vx * 0.4f; }
        if (p->x > (float)SCREEN_SIZE - 1.0f) {
            p->x = (float)SCREEN_SIZE - 1.0f;
            p->vx = -p->vx * 0.4f;
        }
        const float floor = spark_pile_surf(p->x) + spark_rand() * 52.0f;
        if (p->y >= floor && p->vy > 0.0f) {
            /* 落回各自原位（带极小扰动）：堆形立刻恢复，不留薄一层或空档 */
            p->x = p->hx + (spark_rand() - 0.5f) * 2.4f;
            p->y = p->hy + (spark_rand() - 0.5f) * 1.8f;
            p->vx = p->vy = 0.0f;
            p->rest = true;
        }
    }
}

static void spark_impact(float x0, float strength)
{
    const float y0 = spark_pile_surf(x0);
    /* 全场都动：越靠近落点掀得越高，远处保底 16% 幅度 */
    for (uint16_t i = 0; i < s_clock_spark_count; i++) {
        clock_spark_particle_t *p = &s_clock_sparks[i];
        const float dx = p->x - x0;
        const float dy = p->y - y0;
        const float d = sqrtf(dx * dx + dy * dy * 0.30f);
        float f = 1.0f - d / 380.0f;
        if (f < 0.0f) f = 0.0f;
        const float near = 0.16f + f * 0.84f;
        p->vy = -(70.0f + near * 620.0f * strength +
                  spark_rand() * (30.0f + near * 100.0f));
        p->vx = (dx / (fabsf(dx) + 30.0f)) * (35.0f + near * 320.0f) +
                (spark_rand() - 0.5f) * (30.0f + near * 95.0f);
        p->rest = false;
    }
    /* 落点附近再借一批表面颗粒：飞得更高更散 */
    int extra = 8 + (int)(strength * 26.0f);
    for (uint16_t i = 0; i < s_clock_spark_count && extra > 0; i++) {
        clock_spark_particle_t *p = &s_clock_sparks[i];
        if (!p->rest) continue;
        if (fabsf(p->x - x0) > 120.0f) continue;
        p->vy = -(300.0f + spark_rand() * 130.0f);
        p->vx = (spark_rand() - 0.5f) * 280.0f;
        p->rest = false;
        extra--;
    }
    s_spark_active_until = lv_tick_get() + SPARK_AGITATION_MS;
}

/* 单段：按比例缩放 + 纵向压扁（回弹用），alpha < 1 时与背景混合 */
static void spark_seg(uint8_t *buf, int w, int x, int y, int rw, int rh,
                      float scale, float alpha, float squash, int anchor_y)
{
    int sy = (int)lroundf((float)(y - anchor_y) * squash + (float)anchor_y);
    int sh = (int)lroundf((float)rh * squash);
    const int sx = (int)lroundf((float)x * scale);
    const int sw = (int)lroundf((float)rw * scale);
    sy = (int)lroundf((float)sy * scale);
    sh = (int)lroundf((float)sh * scale);
    if (sw < 1) return;
    if (sh < 1) sh = 1;
    if (alpha >= 0.99f) spark_fill(buf, w, sx, sy, sw, sh, SPARK_INK);
    else spark_blend(buf, w, sx, sy, sw, sh, SPARK_INK, alpha);
}

static void spark_digit(uint8_t *buf, int w, int x, int y, char ch,
                        float scale, float alpha, float squash)
{
    const int digit = (ch >= '0' && ch <= '9') ? ch - '0' : 0;
    const char *segs = s_clock_spark_segments[digit];
    const int bottom = y + SPARK_DIGIT_H;
    for (const char *s = segs; *s != '\0'; s++) {
        switch (*s) {
        case 'a': spark_seg(buf, w, x + 6, y, 34, 7, scale, alpha, squash, bottom); break;
        case 'b': spark_seg(buf, w, x + 39, y + 6, 7, 34, scale, alpha, squash, bottom); break;
        case 'c': spark_seg(buf, w, x + 39, y + 42, 7, 34, scale, alpha, squash, bottom); break;
        case 'd': spark_seg(buf, w, x + 6, y + 75, 34, 7, scale, alpha, squash, bottom); break;
        case 'e': spark_seg(buf, w, x, y + 42, 7, 34, scale, alpha, squash, bottom); break;
        case 'f': spark_seg(buf, w, x, y + 6, 7, 34, scale, alpha, squash, bottom); break;
        case 'g': spark_seg(buf, w, x + 6, y + 37, 34, 7, scale, alpha, squash, bottom); break;
        default: break;
        }
    }
}

static void spark_render(uint8_t *buf, int w, float scale, uint32_t now)
{
    const int px_w = (int)lroundf((float)SCREEN_SIZE * scale);

    /* 背景：深灰 + 中心微亮（分层近似径向渐变，成本远低于逐像素） */
    spark_fill(buf, w, 0, 0, w, w, SPARK_BG);
    spark_fill(buf, w, 0, 0, w, (int)(70 * scale), SPARK_RGB(0x16, 0x18, 0x19));
    const int inset = (int)(58 * scale);
    spark_fill(buf, w, inset, (int)(58 * scale), px_w - inset * 2,
               (int)(340 * scale), SPARK_RGB(0x22, 0x26, 0x29));
    const int inset2 = (int)(118 * scale);
    spark_fill(buf, w, inset2, (int)(108 * scale), px_w - inset2 * 2,
               (int)(270 * scale), SPARK_RGB(0x26, 0x2A, 0x2D));

    /* 数字：逐位按动画阶段绘制 */
    char shown[4];
    float yoff[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float alpha[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float squash[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    if (s_spark_anim_active) {
        const float t = (float)(now - s_spark_anim_t0) / 1000.0f;
        for (int i = 0; i < 4; i++) {
            if (!s_spark_anim_changed[i]) {
                shown[i] = s_spark_anim_from[i];
                continue;
            }
            if (t < SPARK_DROP_OLD) {
                const float k = t / SPARK_DROP_OLD;
                shown[i] = s_spark_anim_from[i];
                yoff[i] = 186.0f * k * k;
            } else if (t < SPARK_DROP_OLD + SPARK_SINK) {
                const float k = (t - SPARK_DROP_OLD) / SPARK_SINK;
                shown[i] = s_spark_anim_from[i];
                yoff[i] = 186.0f + k * 54.0f;
                alpha[i] = 1.0f - k;
            } else if (t < SPARK_DROP_OLD + SPARK_SINK + SPARK_DROP_NEW) {
                const float k = (t - SPARK_DROP_OLD - SPARK_SINK) / SPARK_DROP_NEW;
                shown[i] = s_spark_anim_to[i];
                yoff[i] = -230.0f + 230.0f * k * k;
            } else {
                float k = (t - SPARK_DROP_OLD - SPARK_SINK - SPARK_DROP_NEW) / SPARK_SETTLE;
                if (k > 1.0f) k = 1.0f;
                shown[i] = s_spark_anim_to[i];
                squash[i] = 1.0f - sinf(k * 3.14159265f) * 0.12f;
            }
        }
    } else {
        memcpy(shown, s_spark_chars, 4);
    }

    for (int i = 0; i < 4; i++) {
        spark_digit(buf, w, SPARK_TIME_X + s_spark_slot_x[i],
                    SPARK_TIME_TOP + (int)lroundf(yoff[i]), shown[i],
                    scale, alpha[i], squash[i]);
    }
    /* 冒号：不参与掉落 */
    spark_fill(buf, w, (int)((SPARK_TIME_X + SPARK_COLON_X + 3) * scale),
               (int)((SPARK_TIME_TOP + SPARK_DIGIT_H * 0.28f) * scale),
               (int)lroundf(9 * scale), (int)lroundf(9 * scale), SPARK_INK);
    spark_fill(buf, w, (int)((SPARK_TIME_X + SPARK_COLON_X + 3) * scale),
               (int)((SPARK_TIME_TOP + SPARK_DIGIT_H * 0.66f) * scale),
               (int)lroundf(9 * scale), (int)lroundf(9 * scale), SPARK_INK);

    /* 碎屑：画在数字之后，下落的数字下半截会被堆挡住 */
    const bool alive = (int32_t)(now - s_spark_active_until) < 0;
    for (uint16_t i = 0; i < s_clock_spark_count; i++) {
        const clock_spark_particle_t *p = &s_clock_sparks[i];
        float jx = 0.0f, jy = 0.0f;
        if (alive && p->rest) {
            /* 缓慢游动：幅度约 2 px、周期几秒，看着是活的但不是翻腾 */
            const float seed = (float)i * 0.618f;
            jx = sinf((float)now * 0.0016f + seed) * 2.0f +
                 sinf((float)now * 0.0043f + seed * 2.1f) * 0.7f;
            jy = cosf((float)now * 0.0013f + seed * 1.7f) * 1.6f;
        }
        int size = (int)lroundf((float)p->size * scale);
        if (size < 1) size = 1;
        spark_fill(buf, w,
                   (int)lroundf((p->x + jx) * scale),
                   (int)lroundf((float)(CLOCK_SPARK_PILE_TOP + p->y + jy) * scale),
                   size, size, s_clock_spark_colors[p->color]);
    }
}

static void clock_apply_face(void)
{
    const bool spark = s_clock_face != 0;
    lv_obj_t *cream_items[] = {s_clock_cream_face, s_clock_arc, s_clock_time, s_clock_date};
    for (size_t i = 0; i < sizeof(cream_items) / sizeof(cream_items[0]); i++) {
        if (cream_items[i] == NULL) continue;
        if (spark) lv_obj_add_flag(cream_items[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_remove_flag(cream_items[i], LV_OBJ_FLAG_HIDDEN);
    }
    if (s_clock_spark != NULL) {
        if (spark) lv_obj_remove_flag(s_clock_spark, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_clock_spark, LV_OBJ_FLAG_HIDDEN);
    }
}

static void clock_thumb_event(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    s_clock_face = (uint8_t)(uintptr_t)lv_event_get_user_data(event);
    save_clock_face();
    clock_apply_face();
    s_spark_last_minute = -1;
    if (s_clock_picker != NULL) lv_obj_add_flag(s_clock_picker, LV_OBJ_FLAG_HIDDEN);
}

static void clock_picker_event(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    if (lv_event_get_target(event) == s_clock_picker && s_clock_picker != NULL) {
        lv_obj_add_flag(s_clock_picker, LV_OBJ_FLAG_HIDDEN);
    }
}

static void clock_show_picker(void)
{
    if (s_clock_picker == NULL) return;
    s_clock_picker_shown_at = lv_tick_get();
    lv_obj_clear_flag(s_clock_picker, LV_OBJ_FLAG_HIDDEN);
    if (s_clock_thumb_buf != NULL && s_clock_thumb_spark != NULL) {
        spark_render(s_clock_thumb_buf, 168, 168.0f / (float)SCREEN_SIZE, lv_tick_get());
        lv_obj_invalidate(s_clock_thumb_spark);
    }
}

static void clock_spark_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (s_current != s_clock || s_clock_face == 0 || s_clock_spark_buf == NULL ||
        s_clock_sparks == NULL) return;
    if (s_clock_picker != NULL && !lv_obj_has_flag(s_clock_picker, LV_OBJ_FLAG_HIDDEN)) return;

    const uint32_t now = lv_tick_get();
    time_t stamp = time(NULL);
    struct tm local;
    localtime_r(&stamp, &local);

    if (local.tm_year >= 120) {
        char next[4] = {
            (char)('0' + local.tm_hour / 10), (char)('0' + local.tm_hour % 10),
            (char)('0' + local.tm_min / 10), (char)('0' + local.tm_min % 10),
        };
        const int minute_of_day = local.tm_hour * 60 + local.tm_min;
        if (s_spark_last_minute < 0) {
            memcpy(s_spark_chars, next, 4);
            s_spark_last_minute = minute_of_day;
            spark_render(s_clock_spark_buf, SCREEN_SIZE, 1.0f, now);
            lv_obj_invalidate(s_clock_spark);
            return;
        }
        if (!s_spark_anim_active && minute_of_day != s_spark_last_minute) {
            memcpy(s_spark_anim_from, s_spark_chars, 4);
            memcpy(s_spark_anim_to, next, 4);
            bool any = false;
            for (int i = 0; i < 4; i++) {
                s_spark_anim_changed[i] = s_spark_anim_from[i] != s_spark_anim_to[i];
                any = any || s_spark_anim_changed[i];
            }
            s_spark_last_minute = minute_of_day;
            if (any) {
                s_spark_anim_active = true;
                s_spark_anim_impacted = false;
                s_spark_anim_t0 = now;
            } else {
                memcpy(s_spark_chars, next, 4);
            }
        }
    }

    bool redraw = false;
    if (s_spark_anim_active) {
        const float t = (float)(now - s_spark_anim_t0) / 1000.0f;
        if (!s_spark_anim_impacted && t >= SPARK_DROP_OLD) {
            s_spark_anim_impacted = true;
            for (int i = 0; i < 4; i++) {
                if (!s_spark_anim_changed[i]) continue;
                /* 喷发中心正对掉落的那个数字位 */
                spark_impact((float)(SPARK_TIME_X + s_spark_slot_x[i]) + SPARK_DIGIT_W * 0.5f,
                             (i >= 2) ? 0.65f : 0.55f);
            }
        }
        if (t >= SPARK_TOTAL) {
            memcpy(s_spark_chars, s_spark_anim_to, 4);
            s_spark_anim_active = false;
        }
        spark_physics(0.05f);
        redraw = true;
    } else {
        /* 动画结束后还有碎屑没落定就继续算，全静止就停刷 */
        bool moving = false;
        for (uint16_t i = 0; i < s_clock_spark_count; i++) {
            if (!s_clock_sparks[i].rest) { moving = true; break; }
        }
        if (moving) {
            spark_physics(0.05f);
            redraw = true;
        }
    }

    if (redraw) {
        spark_render(s_clock_spark_buf, SCREEN_SIZE, 1.0f, now);
        lv_obj_invalidate(s_clock_spark);
    }
}

static void clock_touch_event(lv_event_t *event)
{
    const lv_event_code_t code = lv_event_get_code(event);
    if (code != LV_EVENT_SHORT_CLICKED && code != LV_EVENT_LONG_PRESSED) return;
    /* 亮屏那一下的触摸不要顺手把时钟关掉。 */
    if (s_wake_touch_in_progress) return;
    if (s_current != s_clock) return;

    if (s_clock_picker != NULL && !lv_obj_has_flag(s_clock_picker, LV_OBJ_FLAG_HIDDEN)) {
        /* 长按弹出后松手可能补一个短按：400 ms 内忽略，避免刚弹出就关掉。 */
        if (code == LV_EVENT_LONG_PRESSED || lv_tick_elaps(s_clock_picker_shown_at) < 400u) return;
        lv_obj_add_flag(s_clock_picker, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (code == LV_EVENT_LONG_PRESSED) {
        clock_show_picker();
        return;
    }
    /* 点一下表示"我在看"：回表情，并把 60 秒重新计时。 */
    s_activity_signal_tick = lv_tick_get();
    load_screen(s_dotii, false);
}

static void clock_refresh(void)
{
    if (s_clock_arc == NULL) return;
    time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);
    const bool time_valid = local.tm_year >= 120;
    const int minute_of_day = time_valid ? local.tm_hour * 60 + local.tm_min : -1;

    if (minute_of_day != s_clock_last_minute) {
        s_clock_last_minute = minute_of_day;
        if (time_valid) {
            const char *const weekdays[] = {
                ui_tr("周日"), ui_tr("周一"), ui_tr("周二"), ui_tr("周三"),
                ui_tr("周四"), ui_tr("周五"), ui_tr("周六"),
            };
            lv_label_set_text_fmt(s_clock_time, "%02d:%02d", local.tm_hour, local.tm_min);
            lv_label_set_text_fmt(s_clock_date, ui_tr("%d月%d日 · %s"),
                                  local.tm_mon + 1, local.tm_mday,
                                  weekdays[local.tm_wday]);
        } else {
            lv_label_set_text(s_clock_time, "");
            lv_label_set_text(s_clock_date, "");
        }
    }

    /* 秒弧：从进入时钟那一刻开始数，不跟系统秒对齐。 */
    const uint32_t elapsed_seconds = lv_tick_elaps(s_clock_seconds_zero) / 1000u;
    const int second = (int)(elapsed_seconds % 60u);
    lv_arc_set_angles(s_clock_arc, 0, (second + 1) * 6);
}

static void build_clock(void)
{
    s_clock = lv_obj_create(NULL);
    set_screen_background(s_clock);
    add_activity_event(s_clock);
    lv_obj_add_event_cb(s_clock, swipe_event, LV_EVENT_GESTURE, NULL);
    lv_obj_add_event_cb(s_clock, clock_touch_event, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(s_clock, clock_touch_event, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_add_flag(s_clock, LV_OBJ_FLAG_CLICKABLE);

    /* 奶油底图：渐变、高光、暗角、刻度、轨道环、兔兔全部在里面。 */
    lv_obj_t *face = lv_image_create(s_clock);
    lv_image_set_src(face, &clock_face_dsc);
    lv_obj_center(face);
    lv_obj_remove_flag(face, LV_OBJ_FLAG_CLICKABLE);
    s_clock_cream_face = face;

    /* 秒弧：底图已经画了轨道环，这里把 arc 自带的轨道设成全透明，只留指示段。
       环的角度原点转到 12 点方向：0° = 12 点，顺时针增长。 */
    s_clock_arc = lv_arc_create(s_clock);
    lv_obj_set_size(s_clock_arc, CLOCK_ARC_SIZE, CLOCK_ARC_SIZE);
    lv_obj_center(s_clock_arc);
    lv_arc_set_rotation(s_clock_arc, 270);
    lv_arc_set_bg_angles(s_clock_arc, 0, 360);
    lv_obj_set_style_arc_opa(s_clock_arc, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_clock_arc, CLOCK_ARC_WIDTH, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_clock_arc, color(CLOCK_ARC_COLOR), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(s_clock_arc, true, LV_PART_INDICATOR);
    lv_obj_remove_style(s_clock_arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(s_clock_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_arc_set_angles(s_clock_arc, 0, 0);

    s_clock_time = make_label(s_clock, "", &ui_font_clock_93, CLOCK_TIME_COLOR);
    lv_obj_align(s_clock_time, LV_ALIGN_TOP_MID, 0, CLOCK_TIME_TOP);

    /* 日期用 20px 中文字体：只有它带「月 / 日 / 周 / 一~六 / ·」这些字形。 */
    s_clock_date = make_label(s_clock, "", &ui_font_detail_20, CLOCK_DATE_COLOR);
    lv_obj_set_style_text_letter_space(s_clock_date, 3, 0);
    lv_obj_set_style_text_align(s_clock_date, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_clock_date, LV_ALIGN_TOP_MID, 0, CLOCK_DATE_TOP);

    /* 星屑表盘：粒子层直接画在 PSRAM 画布上，不占 flash。 */
    s_clock_spark = lv_canvas_create(s_clock);
    lv_obj_set_size(s_clock_spark, SCREEN_SIZE, SCREEN_SIZE);
    lv_obj_center(s_clock_spark);
    lv_obj_remove_flag(s_clock_spark, LV_OBJ_FLAG_CLICKABLE);
    s_clock_sparks = (clock_spark_particle_t *)heap_caps_malloc(
        sizeof(clock_spark_particle_t) * CLOCK_SPARK_MAX, MALLOC_CAP_SPIRAM);
    s_clock_spark_buf = (uint8_t *)heap_caps_malloc(
        (size_t)SCREEN_SIZE * SCREEN_SIZE * 2u, MALLOC_CAP_SPIRAM);
    if (s_clock_spark_buf != NULL) {
        lv_canvas_set_buffer(s_clock_spark, s_clock_spark_buf,
                             SCREEN_SIZE, SCREEN_SIZE, LV_COLOR_FORMAT_RGB565);
        spark_seed();
        spark_render(s_clock_spark_buf, SCREEN_SIZE, 1.0f, lv_tick_get());
    }

    /* 长按弹出层：两个略小的圆形缩略图，共用同一套表盘绘制。 */
    s_clock_picker = lv_obj_create(s_clock);
    lv_obj_remove_style_all(s_clock_picker);
    lv_obj_set_size(s_clock_picker, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_clock_picker, lv_color_hex(0x0A0C0E), 0);
    lv_obj_set_style_bg_opa(s_clock_picker, LV_OPA_90, 0);
    lv_obj_remove_flag(s_clock_picker, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_clock_picker, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_clock_picker, clock_picker_event, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(s_clock_picker, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *cream_thumb = lv_obj_create(s_clock_picker);
    lv_obj_remove_style_all(cream_thumb);
    lv_obj_set_size(cream_thumb, 168, 168);
    lv_obj_set_style_radius(cream_thumb, 84, 0);
    lv_obj_set_style_clip_corner(cream_thumb, true, 0);
    lv_obj_set_style_border_width(cream_thumb, 3, 0);
    lv_obj_set_style_border_color(cream_thumb, color(CLOCK_ARC_COLOR), 0);
    lv_obj_remove_flag(cream_thumb, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(cream_thumb, LV_ALIGN_CENTER, -101, 0);
    lv_obj_add_event_cb(cream_thumb, clock_thumb_event, LV_EVENT_CLICKED, (void *)(uintptr_t)0);
    lv_obj_t *cream_thumb_img = lv_image_create(cream_thumb);
    lv_image_set_src(cream_thumb_img, &clock_face_dsc);
    lv_image_set_scale(cream_thumb_img, (uint32_t)(168u * 256u / SCREEN_SIZE));
    lv_obj_center(cream_thumb_img);
    lv_obj_remove_flag(cream_thumb_img, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *spark_thumb = lv_obj_create(s_clock_picker);
    lv_obj_remove_style_all(spark_thumb);
    lv_obj_set_size(spark_thumb, 168, 168);
    lv_obj_set_style_radius(spark_thumb, 84, 0);
    lv_obj_set_style_clip_corner(spark_thumb, true, 0);
    lv_obj_set_style_border_width(spark_thumb, 3, 0);
    lv_obj_set_style_border_color(spark_thumb, color(CLOCK_ARC_COLOR), 0);
    lv_obj_remove_flag(spark_thumb, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(spark_thumb, LV_ALIGN_CENTER, 101, 0);
    lv_obj_add_event_cb(spark_thumb, clock_thumb_event, LV_EVENT_CLICKED, (void *)(uintptr_t)1);
    s_clock_thumb_spark = lv_canvas_create(spark_thumb);
    lv_obj_set_size(s_clock_thumb_spark, 168, 168);
    lv_obj_remove_flag(s_clock_thumb_spark, LV_OBJ_FLAG_CLICKABLE);
    s_clock_thumb_buf = (uint8_t *)heap_caps_malloc(168u * 168u * 2u, MALLOC_CAP_SPIRAM);
    if (s_clock_thumb_buf != NULL) {
        lv_canvas_set_buffer(s_clock_thumb_spark, s_clock_thumb_buf, 168, 168, LV_COLOR_FORMAT_RGB565);
        spark_render(s_clock_thumb_buf, 168, 168.0f / (float)SCREEN_SIZE, lv_tick_get());
    }

    lv_timer_create(clock_spark_timer_cb, 50, NULL);
    clock_apply_face();

    /* 时钟是环境显示，故意不显示页点。 */
    s_clock_last_minute = -1;
}

static void show_clock(void)
{
    s_clock_seconds_zero = lv_tick_get();
    s_clock_last_minute = -1;
    /* 每次进入时钟屏都重新计时：5 分钟后才插播下一次表情。 */
    s_clock_shown_at = lv_tick_get();
    s_clock_peeking = false;
    /* 立刻填一次时间，避免切进来先空一拍。 */
    clock_refresh();
    s_spark_last_minute = -1;   /* 下一帧 timer 会按当前时间重绘星屑面 */
    load_screen(s_clock, false);
}

/* 控制中心的入口按钮：一个图标 + 外框，风格沿用原快捷按钮的圆角卡片。 */
static lv_obj_t *make_action_button(lv_obj_t *parent, const char *symbol, uint32_t accent)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_size(button, 96, 96);
    lv_obj_set_style_radius(button, 26, 0);
    lv_obj_set_style_bg_color(button, color(COLOR_SURFACE), 0);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(button, 1, 0);
    lv_obj_set_style_border_color(button, color(accent), 0);
    lv_obj_set_style_bg_color(button, color(0x1E2A27), LV_STATE_PRESSED);
    lv_obj_set_style_pad_all(button, 0, 0);
    lv_obj_t *icon = make_label(button, symbol, &lv_font_montserrat_32, accent);
    lv_obj_set_style_transform_scale(icon, 448, 0);
    lv_obj_set_style_transform_pivot_x(icon, LV_PCT(50), 0);
    lv_obj_set_style_transform_pivot_y(icon, LV_PCT(50), 0);
    lv_obj_center(icon);
    return button;
}

static void build_control(void)
{
    s_control = lv_obj_create(NULL);
    set_screen_background(s_control);
    add_activity_event(s_control);
    lv_obj_add_event_cb(s_control, swipe_event, LV_EVENT_GESTURE, NULL);
    lv_obj_t *safe = make_safe(s_control);
    make_centered_title(safe, ui_tr("控制中心"), &s_ui_font, 200, 346, 2, 7);

    lv_obj_t *brightness = make_label(safe, ui_tr("屏幕亮度"), &s_ui_font, COLOR_MUTED);
    lv_obj_set_style_transform_scale(brightness, 282, 0);
    lv_obj_set_pos(brightness, 12, 59);
    s_brightness_slider = lv_slider_create(safe);
    lv_obj_set_size(s_brightness_slider, 330, 22);
    lv_obj_set_pos(s_brightness_slider, 14, 96);
    lv_slider_set_range(s_brightness_slider, 10, 100);
    lv_slider_set_value(s_brightness_slider, s_brightness, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_brightness_slider, color(0x272D2C), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_brightness_slider, color(COLOR_GREEN), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_brightness_slider, color(0xE9FFF7), LV_PART_KNOB);
    lv_obj_add_event_cb(s_brightness_slider, brightness_changed, LV_EVENT_VALUE_CHANGED, NULL);

    /* 原来四个页面直达按钮已去掉：外壳装上后按键难按，这里只需要
       "进设置"和"进电源页"这两个原本只能靠长按实体键到达的入口。 */
    lv_obj_t *settings_button = make_action_button(safe, LV_SYMBOL_SETTINGS, COLOR_CYAN);
    lv_obj_align(settings_button, LV_ALIGN_TOP_MID, -64, 150);
    lv_obj_add_event_cb(settings_button, control_settings_event, LV_EVENT_CLICKED, NULL);
    lv_obj_t *settings_caption = make_label(safe, ui_tr("设置"), &s_ui_font, COLOR_MUTED);
    lv_obj_set_width(settings_caption, 96);
    lv_obj_set_style_text_align(settings_caption, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(settings_caption, LV_ALIGN_TOP_MID, -64, 254);

    lv_obj_t *power_button = make_action_button(safe, LV_SYMBOL_POWER, COLOR_DANGER);
    lv_obj_align(power_button, LV_ALIGN_TOP_MID, 64, 150);
    lv_obj_add_event_cb(power_button, control_power_event, LV_EVENT_CLICKED, NULL);
    lv_obj_t *power_caption = make_label(safe, ui_tr("电源"), &s_ui_font, COLOR_MUTED);
    lv_obj_set_width(power_caption, 96);
    lv_obj_set_style_text_align(power_caption, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(power_caption, LV_ALIGN_TOP_MID, 64, 254);

    s_battery_label = make_label(safe, ui_tr("电量 --"), &s_ui_font, COLOR_MUTED);
    lv_obj_set_width(s_battery_label, 300);
    lv_label_set_long_mode(s_battery_label, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(s_battery_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_battery_label, LV_ALIGN_BOTTOM_MID, 0, -5);
}

static lv_obj_t *make_setting_card(lv_obj_t *parent, const char *title, const char *detail)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_height(card, 88);
    lv_obj_set_style_radius(card, 20, 0);
    lv_obj_set_style_bg_color(card, color(COLOR_SURFACE), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_pad_all(card, 12, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(card, 4, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *title_label = make_label(card, title, &ui_font_detail_20, COLOR_TEXT);
    lv_obj_set_width(title_label, LV_PCT(100));
    lv_label_set_long_mode(title_label, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_t *detail_label = make_label(card, detail, &ui_font_detail_20, COLOR_MUTED);
    lv_label_set_long_mode(detail_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(detail_label, LV_PCT(100));
    lv_obj_set_style_text_align(detail_label, LV_TEXT_ALIGN_LEFT, 0);
    return detail_label;
}

/* 页面可见性开关：写 NVS 后立即刷新页点阵；若关掉的正是当前页，退回首页。 */
static void page_visibility_event(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) return;
    lv_obj_t *toggle = lv_event_get_target_obj(event);
    const int page = (int)(intptr_t)lv_event_get_user_data(event);
    const bool visible = lv_obj_has_state(toggle, LV_STATE_CHECKED);
    if (page == 1) s_page_codex_visible = visible;
    else if (page == 2) s_page_reminder_visible = visible;
    else if (page == 3) s_page_custom_visible = visible;
    save_page_visibility();
    update_page_dots();
    if (!s_screen_saver_active && !s_reminder_visible && !screen_enabled(s_current)) {
        load_screen(first_enabled_screen(), false);
    }
}

/* 一行“名称 + 开关”，detail 非空时占两行（用于久坐提醒显示倒计时状态）。 */
static lv_obj_t *make_page_toggle_row(lv_obj_t *parent, const char *title, const char *detail,
                                      bool checked, int page)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, detail != NULL ? 86 : 64);
    lv_obj_set_style_radius(row, 20, 0);
    lv_obj_set_style_bg_color(row, color(COLOR_SURFACE), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_pad_hor(row, 16, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title_label = make_label(row, title, &ui_font_detail_20, COLOR_TEXT);
    if (detail != NULL) lv_obj_align(title_label, LV_ALIGN_TOP_LEFT, 0, 12);
    else lv_obj_align(title_label, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *detail_label = NULL;
    if (detail != NULL) {
        detail_label = make_label(row, detail, &ui_font_detail_20, COLOR_MUTED);
        lv_label_set_long_mode(detail_label, LV_LABEL_LONG_DOT);
        lv_obj_set_width(detail_label, 208);
        lv_obj_align(detail_label, LV_ALIGN_BOTTOM_LEFT, 0, -12);
    }

    lv_obj_t *toggle = lv_switch_create(row);
    lv_obj_set_size(toggle, 62, 34);
    lv_obj_align(toggle, LV_ALIGN_RIGHT_MID, 0, 0);
    if (checked) lv_obj_add_state(toggle, LV_STATE_CHECKED);
    lv_obj_add_event_cb(toggle, page_visibility_event, LV_EVENT_VALUE_CHANGED,
                        (void *)(intptr_t)page);
    return detail_label;
}

static void build_settings(void)
{
    s_settings = lv_obj_create(NULL);
    set_screen_background(s_settings);
    add_activity_event(s_settings);
    lv_obj_add_event_cb(s_settings, swipe_event, LV_EVENT_GESTURE, NULL);
    lv_obj_t *safe = make_safe(s_settings);
    make_centered_title(safe, ui_tr("设置"), &ui_font_detail_20, 336, 256, 1, -2);

    s_settings_list = lv_obj_create(safe);
    lv_obj_remove_style_all(s_settings_list);
    lv_obj_set_size(s_settings_list, 334, 310);
    lv_obj_align(s_settings_list, LV_ALIGN_TOP_MID, 0, 30);
    lv_obj_set_flex_flow(s_settings_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_settings_list, 10, 0);
    lv_obj_set_scroll_dir(s_settings_list, LV_DIR_VER);

    lv_obj_t *refresh = lv_button_create(s_settings_list);
    lv_obj_set_width(refresh, LV_PCT(100));
    lv_obj_set_height(refresh, 54);
    lv_obj_set_style_radius(refresh, 18, 0);
    lv_obj_set_style_bg_color(refresh, color(COLOR_BLUE_DARK), 0);
    lv_obj_t *refresh_text = make_label(refresh, ui_tr("立即刷新数据"), &ui_font_detail_20, COLOR_TEXT);
    lv_obj_center(refresh_text);
    lv_obj_add_event_cb(refresh, refresh_clicked, LV_EVENT_CLICKED, NULL);

    make_setting_card(s_settings_list, ui_tr("页面显示 · 表情页"), ui_tr("首页，始终显示"));
    make_page_toggle_row(s_settings_list, ui_tr("显示 Harness 页"), NULL, s_page_codex_visible, 1);
    s_settings_reminder_detail = make_page_toggle_row(s_settings_list, ui_tr("显示久坐提醒页"),
                                                      ui_tr("已停止 · 60 分钟"),
                                                      s_page_reminder_visible, 2);
    make_page_toggle_row(s_settings_list, ui_tr("显示自定义页"), NULL, s_page_custom_visible, 3);
    s_settings_wifi = make_setting_card(s_settings_list, ui_tr("网络"), ui_tr("未配置"));
    s_settings_ip = make_setting_card(s_settings_list, ui_tr("设备地址"), "IP --");
    s_settings_bridge = make_setting_card(s_settings_list, ui_tr("Harness 数据源"), ui_tr("未配置"));
    char device_info[72];
    snprintf(device_info, sizeof(device_info), "Dotii %s · ESP-IDF %s",
             esp_app_get_description()->version, esp_get_idf_version());
    make_setting_card(s_settings_list, ui_tr("设备"), device_info);

    s_settings_reset_button = lv_button_create(s_settings_list);
    lv_obj_remove_style_all(s_settings_reset_button);
    lv_obj_set_width(s_settings_reset_button, LV_PCT(100));
    lv_obj_set_height(s_settings_reset_button, 88);
    lv_obj_set_style_radius(s_settings_reset_button, 20, 0);
    lv_obj_set_style_bg_color(s_settings_reset_button, color(0x321A1A), 0);
    lv_obj_set_style_bg_color(s_settings_reset_button, color(0x4A2422), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(s_settings_reset_button, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(s_settings_reset_button, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(s_settings_reset_button, 0, 0);
    lv_obj_set_style_pad_all(s_settings_reset_button, 12, 0);
    lv_obj_set_flex_flow(s_settings_reset_button, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_settings_reset_button, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(s_settings_reset_button, 4, 0);
    lv_obj_remove_flag(s_settings_reset_button, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *reset_title = make_label(s_settings_reset_button, ui_tr("重置配网"), &ui_font_detail_20, COLOR_DANGER);
    lv_obj_set_width(reset_title, LV_PCT(100));
    lv_label_set_long_mode(reset_title, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(reset_title, LV_TEXT_ALIGN_LEFT, 0);
    s_settings_reset_detail = make_label(s_settings_reset_button,
                                         ui_tr("长按 1.2 秒，清除配网信息"),
                                         &ui_font_detail_20, COLOR_MUTED);
    lv_obj_set_width(s_settings_reset_detail, LV_PCT(100));
    lv_label_set_long_mode(s_settings_reset_detail, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_settings_reset_detail, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_add_event_cb(s_settings_reset_button, provisioning_reset_event, LV_EVENT_ALL, NULL);

    register_page_scroll_target(s_settings, s_settings_list);

}

static void build_power(void)
{
    s_power = lv_obj_create(NULL);
    set_screen_background(s_power);
    add_activity_event(s_power);
    lv_obj_add_event_cb(s_power, swipe_event, LV_EVENT_GESTURE, NULL);
    lv_obj_t *safe = make_safe(s_power);
    make_centered_title(safe, ui_tr("电源"), &s_ui_font, 200, 346, 2, 7);

    lv_obj_t *restart = lv_button_create(safe);
    lv_obj_set_size(restart, 156, 132);
    lv_obj_align(restart, LV_ALIGN_CENTER, -86, 0);
    lv_obj_set_style_radius(restart, 28, 0);
    lv_obj_set_style_bg_color(restart, color(0x173D2D), 0);
    lv_obj_set_style_bg_color(restart, color(0x214F3A), LV_STATE_PRESSED);
    lv_obj_t *restart_icon = make_label(restart, LV_SYMBOL_REFRESH, &lv_font_montserrat_32, COLOR_GREEN);
    lv_obj_align(restart_icon, LV_ALIGN_CENTER, 0, -24);
    lv_obj_t *restart_text = make_label(restart, ui_tr("重新启动"), &ui_font_detail_20, COLOR_GREEN);
    lv_obj_set_width(restart_text, 132);
    lv_obj_set_style_text_align(restart_text, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(restart_text, LV_ALIGN_CENTER, 0, 24);
    lv_obj_add_event_cb(restart, restart_event, LV_EVENT_ALL, NULL);

    lv_obj_t *shutdown = lv_button_create(safe);
    lv_obj_set_size(shutdown, 156, 132);
    lv_obj_align(shutdown, LV_ALIGN_CENTER, 86, 0);
    lv_obj_set_style_radius(shutdown, 28, 0);
    lv_obj_set_style_bg_color(shutdown, color(0x3A1D1D), 0);
    lv_obj_set_style_bg_color(shutdown, color(0x572725), LV_STATE_PRESSED);
    lv_obj_t *shutdown_icon = make_label(shutdown, LV_SYMBOL_POWER, &lv_font_montserrat_32, COLOR_DANGER);
    lv_obj_align(shutdown_icon, LV_ALIGN_CENTER, 0, -24);
    lv_obj_t *shutdown_text = make_label(shutdown, ui_tr("关机"), &ui_font_detail_20, COLOR_DANGER);
    lv_obj_set_width(shutdown_text, 132);
    lv_obj_set_style_text_align(shutdown_text, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(shutdown_text, LV_ALIGN_CENTER, 0, 24);
    lv_obj_add_event_cb(shutdown, shutdown_event, LV_EVENT_ALL, NULL);

    lv_obj_t *hint = make_label(safe, ui_tr("按住 1.2 秒确认\n向右滑动取消"), &ui_font_detail_20, COLOR_MUTED);
    lv_obj_set_width(hint, 330);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(hint, 6, 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -2);
}

static void update_snapshot(const codex_snapshot_t *snapshot)
{
    if (!s_dotii_state_seen || snapshot->dotii_state_token != s_dotii_state_token ||
        snapshot->dotii_state_assigned != s_dotii_state_assigned ||
        snapshot->dotii_state_duration_ms != s_dotii_state_duration_ms ||
        snapshot->dotii_expression != s_dotii_state_expression) {
        s_dotii_state_seen = true;
        s_dotii_state_token = snapshot->dotii_state_token;
        s_dotii_state_assigned = snapshot->dotii_state_assigned;
        s_dotii_state_duration_ms = snapshot->dotii_state_duration_ms;
        s_dotii_state_expression = snapshot->dotii_expression;
        s_dotii_state_started = lv_tick_get();
        /* 外部状态变了 = 不再是"空闲"：重置 60 秒计时，并且把时钟切回表情。
           等 DeepSeek harness 接入后，喂进来的就是 harness 的活动信号。 */
        s_activity_signal_tick = lv_tick_get();
        /* harness 状态有变，时钟插播循环立刻结束，让状态一直亮着。 */
        s_clock_peeking = false;
        if (s_current == s_clock) load_screen(s_dotii, false);
    }
    s_snapshot = *snapshot;
    if (snapshot->docked_rotation_tenths >= DISPLAY_ANGLE_MIN_TENTHS &&
        snapshot->docked_rotation_tenths <= DISPLAY_ANGLE_MAX_TENTHS &&
        (snapshot->docked_rotation_tenths != s_display_angle_tenths ||
         snapshot->screen_off_timeout_seconds != s_screen_off_timeout_seconds ||
         snapshot->sleep_timeout_seconds != s_sleep_timeout_seconds ||
         snapshot->charging_screen_off_timeout_seconds != s_charging_screen_off_timeout_seconds ||
         snapshot->charging_sleep_timeout_seconds != s_charging_sleep_timeout_seconds ||
         snapshot->screen_off_page != s_screen_off_page ||
         snapshot->display_revision != s_display_revision)) {
        const bool timeout_changed =
            snapshot->screen_off_timeout_seconds != s_screen_off_timeout_seconds ||
            snapshot->sleep_timeout_seconds != s_sleep_timeout_seconds ||
            snapshot->charging_screen_off_timeout_seconds != s_charging_screen_off_timeout_seconds ||
            snapshot->charging_sleep_timeout_seconds != s_charging_sleep_timeout_seconds;
        const bool screen_off_page_changed = snapshot->screen_off_page != s_screen_off_page;
        s_display_angle_tenths = snapshot->docked_rotation_tenths;
        s_screen_off_timeout_seconds = snapshot->screen_off_timeout_seconds;
        s_sleep_timeout_seconds = snapshot->sleep_timeout_seconds;
        s_charging_screen_off_timeout_seconds = snapshot->charging_screen_off_timeout_seconds;
        s_charging_sleep_timeout_seconds = snapshot->charging_sleep_timeout_seconds;
        s_screen_off_page = snapshot->screen_off_page <= DISPLAY_SCREEN_OFF_PAGE_DOTII
            ? snapshot->screen_off_page : DISPLAY_SCREEN_OFF_PAGE_NONE;
        s_display_revision = snapshot->display_revision;
        save_display_settings();
        bsp_display_transform_set_angle(s_display_angle_tenths);
        if (timeout_changed || screen_off_page_changed) {
            if (s_screen_saver_active) exit_screen_saver();
            s_last_activity = lv_tick_get();
        }
        if (s_current != NULL) lv_obj_invalidate(s_current);
    }
    if (!snapshot->valid || snapshot->stale || !snapshot->weekly_available) {
        lv_label_set_text(s_percent, "--");
        lv_arc_set_value(s_main_arc, 0);
        lv_obj_set_style_arc_color(s_main_arc, color(0x59605E), LV_PART_INDICATOR);
    } else {
        lv_label_set_text_fmt(s_percent, "%d%%", snapshot->weekly_remaining_percent);
        lv_arc_set_value(s_main_arc, snapshot->weekly_remaining_percent);
        lv_obj_set_style_arc_color(s_main_arc, color(COLOR_BLUE), LV_PART_INDICATOR);
    }

    uint32_t status_color = COLOR_MUTED;
    if (snapshot->status == CODEX_STATUS_WORKING || snapshot->status == CODEX_STATUS_COMPLETED) status_color = COLOR_GREEN;
    else if (snapshot->status == CODEX_STATUS_WAITING) status_color = COLOR_WARNING;
    else if (snapshot->status == CODEX_STATUS_FAILED) status_color = COLOR_DANGER;
    lv_label_set_text(s_status, app_state_status_text(snapshot->status));
    lv_obj_set_style_text_color(s_status, color(status_color), 0);
    lv_obj_set_style_text_outline_stroke_color(s_status, color(status_color), 0);
    lv_obj_set_style_bg_color(s_status_dot, color(status_color), 0);
    lv_obj_set_style_bg_color(s_status_pill, color(status_color), 0);
    lv_obj_set_style_bg_opa(s_status_pill, LV_OPA_20, 0);

    set_weekly_token_text(s_weekly_tokens, snapshot->weekly_tokens_available, snapshot->weekly_tokens);
    if (snapshot->weekly_available && snapshot->reset_date[0]) {
        const char *space = strchr(snapshot->reset_date, ' ');
        if (space != NULL) {
            lv_label_set_text_fmt(s_reset_day, "%.*s", (int)(space - snapshot->reset_date), snapshot->reset_date);
            lv_label_set_text(s_reset_time, space + 1);
        } else {
            lv_label_set_text(s_reset_day, snapshot->reset_date);
            lv_label_set_text(s_reset_time, "");
        }
    } else {
        lv_label_set_text(s_reset_day, "--");
        lv_label_set_text(s_reset_time, "");
    }

    if (!snapshot->valid || snapshot->stale || !snapshot->five_hour_available) {
        lv_label_set_text(s_plus_five_percent, "--");
        lv_arc_set_value(s_plus_five_arc, 0);
        lv_obj_set_style_arc_color(s_plus_five_arc, color(0x59605E), LV_PART_INDICATOR);
        set_usage_reset_text(s_plus_five_reset, "", true);
    } else {
        lv_label_set_text_fmt(s_plus_five_percent, "%d%%", snapshot->five_hour_remaining_percent);
        lv_arc_set_value(s_plus_five_arc, snapshot->five_hour_remaining_percent);
        lv_obj_set_style_arc_color(s_plus_five_arc, color(COLOR_ORANGE), LV_PART_INDICATOR);
        set_usage_reset_text(s_plus_five_reset, snapshot->five_hour_reset_date, true);
    }
    if (!snapshot->valid || snapshot->stale || !snapshot->weekly_available) {
        lv_label_set_text(s_plus_weekly_percent, "--");
        lv_arc_set_value(s_plus_weekly_arc, 0);
        lv_obj_set_style_arc_color(s_plus_weekly_arc, color(0x59605E), LV_PART_INDICATOR);
        set_weekly_reset_text(s_plus_weekly_reset_day, s_plus_weekly_reset, "");
    } else {
        lv_label_set_text_fmt(s_plus_weekly_percent, "%d%%", snapshot->weekly_remaining_percent);
        lv_arc_set_value(s_plus_weekly_arc, snapshot->weekly_remaining_percent);
        lv_obj_set_style_arc_color(s_plus_weekly_arc, color(COLOR_BLUE_USAGE), LV_PART_INDICATOR);
        set_weekly_reset_text(s_plus_weekly_reset_day, s_plus_weekly_reset,
                              snapshot->reset_date);
    }
    uint32_t plus_status_color = COLOR_MUTED;
    if (snapshot->status == CODEX_STATUS_WORKING || snapshot->status == CODEX_STATUS_COMPLETED) plus_status_color = COLOR_GREEN;
    else if (snapshot->status == CODEX_STATUS_WAITING) plus_status_color = COLOR_WARNING;
    else if (snapshot->status == CODEX_STATUS_FAILED) plus_status_color = COLOR_DANGER;
    lv_label_set_text(s_plus_status, app_state_status_text(snapshot->status));
    lv_obj_set_width(s_plus_status_pill, 224);
    lv_obj_set_style_text_color(s_plus_status, color(plus_status_color), 0);
    lv_obj_set_style_text_outline_stroke_color(s_plus_status, color(plus_status_color), 0);
    lv_obj_set_style_bg_color(s_plus_status_pill, color(plus_status_color), 0);
    lv_obj_set_style_bg_opa(s_plus_status_pill, LV_OPA_20, 0);
    render_codex_detail();

    bool bambu_online = snapshot->bambu_configured && snapshot->bambu_connected;
    uint32_t bambu_status_color = !bambu_online ? COLOR_MUTED :
        snapshot->bambu_status == BAMBU_STATUS_FAULT ? COLOR_DANGER :
        snapshot->bambu_status == BAMBU_STATUS_PAUSED ? COLOR_WARNING : COLOR_BAMBU;
    lv_arc_set_value(s_bambu_arc, bambu_online ? snapshot->bambu_progress : 0);
    lv_obj_set_style_arc_color(s_bambu_arc,
                               color(snapshot->bambu_status == BAMBU_STATUS_FAULT ? COLOR_DANGER :
                                     snapshot->bambu_status == BAMBU_STATUS_PAUSED ? COLOR_WARNING : COLOR_BAMBU),
                               LV_PART_INDICATOR);
    lv_label_set_text(s_bambu_status,
                      app_state_bambu_status_text(snapshot->bambu_status));
    lv_obj_set_style_text_color(s_bambu_status, color(bambu_status_color), 0);
    lv_obj_set_style_text_outline_stroke_color(s_bambu_status, color(bambu_status_color), 0);
    lv_obj_set_style_bg_color(s_bambu_status_dot, color(bambu_status_color), 0);
    lv_obj_set_style_bg_color(s_bambu_status_pill, color(bambu_status_color), 0);
    lv_obj_set_style_bg_opa(s_bambu_status_pill, LV_OPA_20, 0);
    if (bambu_online) lv_label_set_text_fmt(s_bambu_percent, "%u%%", snapshot->bambu_progress);
    else lv_label_set_text(s_bambu_percent, "--");
    if (bambu_online && snapshot->bambu_remaining_minutes > 0) {
        if (snapshot->bambu_remaining_minutes >= 60) {
            lv_label_set_text_fmt(s_bambu_remaining, "%uh%02um",
                                  snapshot->bambu_remaining_minutes / 60,
                                  snapshot->bambu_remaining_minutes % 60);
        } else {
            lv_label_set_text_fmt(s_bambu_remaining, "%um", snapshot->bambu_remaining_minutes);
        }
    } else lv_label_set_text(s_bambu_remaining, "--");
    struct tm finish_local;
    if (snapshot->bambu_finish_at > 0 && localtime_r(&snapshot->bambu_finish_at, &finish_local) != NULL) {
        lv_label_set_text_fmt(s_bambu_finish, "%02d:%02d", finish_local.tm_hour, finish_local.tm_min);
    } else lv_label_set_text(s_bambu_finish, "--");
    lv_label_set_text(s_bambu_filename, snapshot->bambu_filename[0] ? snapshot->bambu_filename : "--");
    lv_label_set_text_fmt(s_bambu_filament, ui_tr("耗材 %s"),
                          snapshot->bambu_filament[0] ? snapshot->bambu_filament : "--");
    if (snapshot->bambu_layer_total > 0) {
        lv_label_set_text_fmt(s_bambu_layer, ui_tr("层数 %u/%u"),
                              snapshot->bambu_layer_current, snapshot->bambu_layer_total);
    } else lv_label_set_text(s_bambu_layer, ui_tr("层数 --"));

    if (snapshot->bambu_camera_available) {
        if (s_bambu_camera_revision != snapshot->bambu_camera_revision) {
            if (!s_bambu_camera_pixels) s_bambu_camera_pixels = heap_caps_malloc(320 * 180 * 2,
                                                          MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            /* LVGL owns this copy. USB/Wi-Fi can then reuse their receive
               buffers without repainting a frame while it is being written. */
            if (s_bambu_camera_pixels && connectivity_copy_bambu_camera(
                    snapshot->bambu_camera_revision, s_bambu_camera_pixels, 320 * 180 * 2)) {
                if (s_bambu_camera_revision != 0) lv_image_cache_drop(&s_bambu_camera_dsc);
                memset(&s_bambu_camera_dsc, 0, sizeof(s_bambu_camera_dsc));
                s_bambu_camera_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
                s_bambu_camera_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
                s_bambu_camera_dsc.header.w = 320;
                s_bambu_camera_dsc.header.h = 180;
                s_bambu_camera_dsc.header.stride = 320 * 2;
                s_bambu_camera_dsc.data_size = 320 * 180 * 2;
                s_bambu_camera_dsc.data = s_bambu_camera_pixels;
                lv_image_set_src(s_bambu_camera, &s_bambu_camera_dsc);
                s_bambu_camera_revision = snapshot->bambu_camera_revision;
            }
        }
        if (s_bambu_camera_revision != 0) {
            lv_obj_remove_flag(s_bambu_camera, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_bambu_camera_empty, LV_OBJ_FLAG_HIDDEN);
        }
    } else {
        lv_obj_add_flag(s_bambu_camera, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_bambu_camera_empty, LV_OBJ_FLAG_HIDDEN);
    }

    uint32_t custom_accent = snapshot->custom_accent ? snapshot->custom_accent : COLOR_WARNING;
    lv_label_set_text(s_custom_title, snapshot->custom_title[0] ? snapshot->custom_title : ui_tr("我的页面"));
    lv_label_set_text(s_custom_value, snapshot->custom_value[0] ? snapshot->custom_value : "--");
    lv_label_set_text(s_custom_body, snapshot->custom_body[0] ? snapshot->custom_body : ui_tr("暂无说明"));
    lv_label_set_text(s_custom_footer, snapshot->custom_footer[0] ? snapshot->custom_footer : ui_tr("Dotii 自定义"));
    lv_obj_set_style_text_color(s_custom_value, color(custom_accent), 0);
    lv_obj_set_style_arc_color(s_custom_ring, color(snapshot->custom_ring_start), LV_PART_INDICATOR);
    lv_arc_set_value(s_custom_ring, 100);
    const uint8_t *custom_image = snapshot->custom_image_available ?
        connectivity_custom_image_data(snapshot->custom_image_revision) : NULL;
    size_t animation_size = 0;
    const uint8_t *custom_animation = snapshot->custom_animation_available ?
        connectivity_custom_animation_data(snapshot->custom_animation_revision, &animation_size) : NULL;
    const bool show_animation = custom_animation != NULL && animation_size > 0;
    if (show_animation) {
        if (s_custom_animation_revision != snapshot->custom_animation_revision) {
            if (s_custom_animation_revision != 0) lv_image_cache_drop(&s_custom_animation_dsc);
            memset(&s_custom_animation_dsc, 0, sizeof(s_custom_animation_dsc));
            s_custom_animation_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
            s_custom_animation_dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
            s_custom_animation_dsc.header.w = SCREEN_SIZE;
            s_custom_animation_dsc.header.h = SCREEN_SIZE;
            s_custom_animation_dsc.data_size = (uint32_t)animation_size;
            s_custom_animation_dsc.data = custom_animation;
            lv_gif_set_src(s_custom_gif, &s_custom_animation_dsc);
            s_custom_animation_revision = snapshot->custom_animation_revision;
        }
        lv_obj_remove_flag(s_custom_gif, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_custom_image, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_custom_ring, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_custom_title, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_custom_value, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_custom_body, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_custom_footer, LV_OBJ_FLAG_HIDDEN);
    } else if (custom_image != NULL) {
        lv_obj_add_flag(s_custom_gif, LV_OBJ_FLAG_HIDDEN);
        if (s_custom_image_revision != snapshot->custom_image_revision) {
            if (s_custom_image_revision != 0) {
                lv_image_cache_drop(&s_custom_image_dsc);
            }
            memset(&s_custom_image_dsc, 0, sizeof(s_custom_image_dsc));
            s_custom_image_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
            s_custom_image_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
            s_custom_image_dsc.header.w = SCREEN_SIZE;
            s_custom_image_dsc.header.h = SCREEN_SIZE;
            s_custom_image_dsc.header.stride = SCREEN_SIZE * 2;
            s_custom_image_dsc.data_size = SCREEN_SIZE * SCREEN_SIZE * 2;
            s_custom_image_dsc.data = custom_image;
            lv_image_set_src(s_custom_image, &s_custom_image_dsc);
            s_custom_image_revision = snapshot->custom_image_revision;
        }
        lv_obj_remove_flag(s_custom_image, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_custom_ring, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_custom_title, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_custom_value, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_custom_body, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_custom_footer, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_custom_gif, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_custom_image, LV_OBJ_FLAG_HIDDEN);
        if (snapshot->custom_ring_enabled) lv_obj_remove_flag(s_custom_ring, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_custom_ring, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_custom_title, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_custom_value, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_custom_body, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_custom_footer, LV_OBJ_FLAG_HIDDEN);
    }
    /* 新图/新动画到达：直接跳到自定义页显示，等用户点一下才回表情页。
       只在页面环上抢屏，设置/控制中心/电源页不打断。 */
    const bool new_custom_content =
        (snapshot->custom_image_available &&
         snapshot->custom_image_revision != s_custom_image_revision_seen) ||
        (snapshot->custom_animation_available &&
         snapshot->custom_animation_revision != s_custom_animation_revision_seen);
    if (s_custom_revision_seen_valid && new_custom_content && page_enabled(3)) {
        s_custom_autoshow = true;
        /* 新图到达同样终止时钟插播循环，图片一直显示到用户点一下。 */
        s_clock_peeking = false;
        s_activity_signal_tick = lv_tick_get();
        if (page_index_of_screen(s_current) >= 0) load_screen(s_custom, false);
    }
    s_custom_image_revision_seen = snapshot->custom_image_revision;
    s_custom_animation_revision_seen = snapshot->custom_animation_revision;
    s_custom_revision_seen_valid = true;
    render_dotii_expression();
    update_page_dots();

    if ((s_current == s_main || s_current == s_plus_main) && s_current != page_screen(1)) {
        load_screen(page_screen(1), false);
    } else if (!s_screen_saver_active && !s_reminder_visible && !screen_enabled(s_current)) {
        /* 首页 page_enabled(0) 恒为 true，因此表情页不会再被这里踢走；
           这条兜底只处理"当前停在某个已被关掉的模块页"的情况。 */
        load_screen(first_enabled_screen(), false);
    }
}

static void ui_timer(lv_timer_t *timer)
{
    (void)timer;
    ui_language_refresh();
    state_ui_set_power(s_battery, s_external_power, s_charging);
    if (xQueueReceive(s_snapshot_queue, &s_snapshot, 0) == pdTRUE) update_snapshot(&s_snapshot);

    time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);
    char clock[8];
    if (local.tm_year >= 120) snprintf(clock, sizeof(clock), "%02d:%02d", local.tm_hour, local.tm_min);
    else strlcpy(clock, "--:--", sizeof(clock));
    lv_label_set_text(s_time_main, clock);
    lv_label_set_text(s_plus_time, clock);
    lv_label_set_text(s_time_detail, clock);
    lv_label_set_text(s_time_bambu_main, clock);
    lv_label_set_text(s_time_bambu_detail, clock);

    char summary[80];
    connectivity_get_summary(summary, sizeof(summary));
    lv_label_set_text(s_settings_wifi, summary);
    connectivity_get_ip(summary, sizeof(summary));
    lv_label_set_text_fmt(s_settings_ip, "IP %s", summary);
    connectivity_get_bridge_summary(summary, sizeof(summary));
    lv_label_set_text(s_settings_bridge, summary);

    uint32_t inactive_ms = lv_tick_elaps(s_last_activity);
    if (s_ignore_next_dotii_click && inactive_ms > 1000) {
        s_ignore_next_dotii_click = false;
    }
    /* 久坐提醒展示期间冻结一切页面切换：提醒必须亮着直到用户确认。 */
    if (s_reminder_visible) return;
    /* 非表情页停留 30 秒无操作 → 自动回到表情首页。
       时钟页和新图自动跳出的自定义页不参与这条规则：正被"主动显示"的东西
       不能 30 秒自己跑掉。 */
    if (s_current != s_clock && !s_custom_autoshow) {
        if (s_screen_on && !s_screen_saver_active && s_current != s_dotii &&
            inactive_ms > IDLE_RETURN_HOME_MS) {
            load_screen(s_dotii, false);
        }
    }
    /* 新图自动跳出的状态，只在还停在自定义页时有效；用户自己滑走就算看过。 */
    if (s_custom_autoshow && s_current != s_custom) s_custom_autoshow = false;
    /* 表情页空闲够久 → 换成时钟。状态一变由 update_snapshot 切回来。
       只有空闲或连不上时才允许进时钟，干活期间屏幕留给状态表情。 */
    if (s_current == s_dotii && s_screen_on && !s_screen_saver_active && !s_clock_peeking &&
        dotii_clock_allowed() &&
        lv_tick_elaps(s_activity_signal_tick) >= IDLE_CLOCK_MS) {
        show_clock();
    }
    /* 时钟屏每看满 5 分钟，插播 20 秒表情，然后回到时钟，如此往复。
       状态一变（update_snapshot）或新图到达（s_custom_autoshow）会清掉
       s_clock_peeking，插播循环就此结束。 */
    if (s_clock_peeking) {
        if (s_current == s_dotii) {
            if (lv_tick_elaps(s_clock_peek_started) >= CLOCK_FACE_PEEK_MS) show_clock();
        } else {
            /* 回到时钟或用户滑走：本轮插播结束，重新按 5 分钟起算。 */
            s_clock_peeking = false;
            s_clock_shown_at = lv_tick_get();
        }
    } else if (s_current == s_clock &&
               lv_tick_elaps(s_clock_shown_at) >= CLOCK_FACE_PEEK_INTERVAL_MS) {
        s_clock_peeking = true;
        s_clock_peek_started = lv_tick_get();
        load_screen(s_dotii, false);
    }
    if (s_current == s_clock) clock_refresh();
    /* 自动熄屏与自动深睡已关闭：这台设备当桌面常亮屏用。
       屏幕只会在手动短按 PWR 键时熄灭；深睡只能靠手动关机或拔电。 */
}

void state_ui_start(QueueHandle_t snapshot_queue)
{
    s_snapshot_queue = snapshot_queue;
    /* Conversation text and its render cache grow on demand in PSRAM so a
       complete Codex reply is not truncated to a fixed character budget. */
    s_detail_task = heap_caps_calloc(1, sizeof(*s_detail_task),
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    load_persisted_settings();
    /* BSP 初始化时把亮度拉到了 100%，这里立刻把界面记录的亮度落到硬件上。
       否则开机后一直到第一次熄屏/唤醒之前，屏幕都是满亮度。 */
    bsp_display_brightness_set(s_brightness);
    ESP_ERROR_CHECK(bsp_display_transform_set_angle(s_display_angle_tenths));
    s_ui_font = ui_font_fixed_20;
    s_ui_font.fallback = &ui_font_detail_20;
    build_main();
    build_plus_main();
    build_detail();
    build_bambu();
    build_custom();
    build_dotii();
    build_clock();
    build_reminder();
    build_reminder_setup();
    build_settings();
    build_control();
    build_power();
    /* 首页为表情页（page_screen(0)）。
     * 关键修复（改动 3 根因）：build_main() 复用了 lv_screen_active() 作为
     * Codex 页，所以开机时 LVGL 的活动屏幕仍是 s_main。之前只给 s_current
     * 赋值并 invalidate，从未真正 load 表情页 —— 显示层停在 Codex 弧线页，
     * 而逻辑层却认为已在首页，update_snapshot 的兜底也因此不会触发。
     * 必须在首帧渲染前真正切换活动屏幕。 */
    s_current = page_screen(0);
    s_last_activity = lv_tick_get();
    /* 开机也算一次"刚有动静"，60 秒后才轮到时钟。 */
    s_activity_signal_tick = s_last_activity;
    lv_screen_load_anim(s_current, LV_SCREEN_LOAD_ANIM_NONE, 0, 0, false);
    lv_obj_invalidate(s_current);
    /* Push one complete first frame while the caller still owns the BSP LVGL
       lock.  Subsequent timer updates can then use partial refresh safely. */
    ui_language_refresh();
    lv_refr_now(NULL);
    /* One-second updates are sufficient for the clock and avoid redrawing the
       full AMOLED frame twice for the same displayed second. */
    lv_timer_create(ui_timer, 1000, NULL);
    /* The compact geometric character uses eight 100 ms phases. */
    lv_timer_create(dotii_timer, 100, NULL);
    /* 久坐提醒：100 ms 轮询，既用于到点触发，也用于闪屏节奏。 */
    /* 久坐提醒默认停止，由设置页手动开始，不再开机自动计时。 */
    reminder_stop();
    lv_timer_create(reminder_timer, 100, NULL);
}

void state_ui_button_a_short(void)
{
    /* 提醒生效时任意按键都视为"我已活动"，先确认再回到正常页面。 */
    if (s_reminder_visible) {
        dismiss_reminder();
        return;
    }
    if (s_screen_saver_active) {
        exit_screen_saver();
        return;
    }
    if (!s_screen_on) {
        screen_wake();
        return;
    }
    if (s_current == s_power) return;
    if (s_current == s_control) {
        load_screen_with_transition(enabled_return_screen(s_before_control), TRANSITION_CONTROL_UP);
        return;
    }
    if (s_current == s_settings) {
        load_screen(first_enabled_screen(), false);
        return;
    }
    const int current_page = page_index_of_screen(s_current);
    if (current_page < 0) {
        load_screen(first_enabled_screen(), true);
        return;
    }
    for (uint8_t offset = 1; offset <= PAGE_COUNT; ++offset) {
        uint8_t next = (uint8_t)((current_page + offset) % PAGE_COUNT);
        if (page_enabled(next)) {
            load_screen(page_screen(next), true);
            return;
        }
    }
}

void state_ui_button_a_long(void)
{
    if (s_screen_saver_active) {
        exit_screen_saver();
        return;
    }
    if (!s_screen_on) {
        screen_wake();
        return;
    }
    if (s_current == s_power) return;
    if (s_current == s_settings) {
        load_screen(first_enabled_screen(), false);
    } else {
        load_screen(s_settings, true);
    }
}

void state_ui_button_b_short(void)
{
    if (s_screen_saver_active) {
        exit_screen_saver();
        return;
    }
    if (!s_screen_on) {
        screen_wake();
        return;
    }
    if (enter_screen_saver()) return;
    s_last_activity = lv_tick_get();
    screen_off();
}

void state_ui_button_b_long(void)
{
    if (s_screen_saver_active) {
        exit_screen_saver();
        return;
    }
    if (!s_screen_on) {
        screen_wake();
        return;
    }
    if (s_current == s_power) return;
    s_before_power = s_current;
    load_screen_with_transition(s_power, TRANSITION_DIRECT);
}

void state_ui_set_power(uint8_t percent, bool external_power, bool charging)
{
    if (s_external_power != external_power) {
        s_external_power = external_power;
        s_last_activity = lv_tick_get();
    }
    s_battery = percent;
    s_charging = charging;
    if (percent <= 100) {
        lv_label_set_text_fmt(s_battery_label,
                              charging ? ui_tr("电量 %u%% · 充电中") :
                              external_power ? ui_tr("电量 %u%% · 充电中") : ui_tr("电量 %u%%"),
                              percent);
    } else {
        lv_label_set_text(s_battery_label,
                          charging ? ui_tr("电量 -- · 充电中") :
                          external_power ? ui_tr("电量 -- · 充电中") : ui_tr("电量 --"));
    }
}
