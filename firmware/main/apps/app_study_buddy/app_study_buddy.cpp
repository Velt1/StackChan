/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include "app_study_buddy.h"
#include <hal/hal.h>
#include <hal/board/hal_bridge.h>
#include <mooncake.h>
#include <mooncake_log.h>
#include <stackchan/stackchan.h>
#include <stackchan/avatar/skins/default/default.h>
#include <stackchan/modifiers/modifiers.h>
#include <apps/common/common.h>
#include <chrono>
#include <cstdio>

using namespace mooncake;
using namespace stackchan;
using namespace uitk::lvgl_cpp;

static const char* TAG = "StudyBuddy";

/* -------------------------------------------------------------------------- */
/*  Constructor & lifecycle                                                     */
/* -------------------------------------------------------------------------- */

AppStudyBuddy::AppStudyBuddy()
{
    setAppInfo().name             = "STUDY";
    static uint32_t theme_color   = 0x00AA44;
    setAppInfo().userData         = (void*)&theme_color;
}

void AppStudyBuddy::onCreate()
{
    mclog::tagInfo(TAG, "on create");
}

void AppStudyBuddy::onOpen()
{
    mclog::tagInfo(TAG, "on open");

    LvglLockGuard lock;

    // Full-screen avatar face in background
    auto avatar = std::make_unique<avatar::DefaultAvatar>();
    avatar->init(lv_screen_active());
    GetStackChan().attachAvatar(std::move(avatar));
    GetStackChan().addModifier(std::make_unique<BlinkModifier>());
    GetStackChan().addModifier(std::make_unique<IdleMotionModifier>());

    // ── Top bar ───────────────────────────────────────────────────────────────
    _top_bar = std::make_unique<Container>(lv_screen_active());
    _top_bar->setSize(320, 38);
    _top_bar->align(LV_ALIGN_TOP_MID, 0, 0);
    _top_bar->setBgColor(lv_color_hex(0x111111));
    _top_bar->setBgOpa(LV_OPA_80);
    _top_bar->setBorderWidth(0);
    _top_bar->setRadius(0);
    _top_bar->setPaddingAll(4);

    _lbl_state = std::make_unique<Label>(_top_bar->get());
    _lbl_state->setTextFont(&lv_font_montserrat_20);
    _lbl_state->setTextColor(lv_color_hex(0xAAAAAA));
    _lbl_state->align(LV_ALIGN_LEFT_MID, 8, 0);
    _lbl_state->setText("BEREIT");

    _lbl_timer = std::make_unique<Label>(_top_bar->get());
    _lbl_timer->setTextFont(&lv_font_montserrat_20);
    _lbl_timer->setTextColor(lv_color_hex(0xFFFFFF));
    _lbl_timer->align(LV_ALIGN_RIGHT_MID, -8, 0);
    _lbl_timer->setText("--:--");

    // ── Bottom bar ────────────────────────────────────────────────────────────
    _bot_bar = std::make_unique<Container>(lv_screen_active());
    _bot_bar->setSize(320, 40);
    _bot_bar->align(LV_ALIGN_BOTTOM_MID, 0, 0);
    _bot_bar->setBgColor(lv_color_hex(0x111111));
    _bot_bar->setBgOpa(LV_OPA_80);
    _bot_bar->setBorderWidth(0);
    _bot_bar->setRadius(0);
    _bot_bar->setPaddingAll(4);

    _lbl_dist = std::make_unique<Label>(_bot_bar->get());
    _lbl_dist->setTextFont(&lv_font_montserrat_14);
    _lbl_dist->setTextColor(lv_color_hex(0xAAAAAA));
    _lbl_dist->align(LV_ALIGN_LEFT_MID, 8, 0);
    _lbl_dist->setText("Ablenkungen: 0");

    _btn_action = std::make_unique<Button>(_bot_bar->get());
    _btn_action->setSize(96, 28);
    _btn_action->align(LV_ALIGN_RIGHT_MID, -4, 0);
    _btn_action->label().setTextFont(&lv_font_montserrat_14);
    _btn_action->label().setText("Starten");
    _btn_action->onClick().connect([this]() {
        if (_state == State::Idle) {
            start_focus();
        } else {
            go_idle();
        }
    });

    set_leds(50, 50, 50);

    view::create_home_indicator([&]() { close(); }, 0x00AA44, 0x004422);
    view::create_status_bar(0x00AA44, 0x004422);
}

void AppStudyBuddy::onRunning()
{
    // ── 1. Read camera result (no LVGL lock needed) ───────────────────────────
    bool distraction_detected = false;
    {
        std::lock_guard<std::mutex> lk(_cam_mutex);
        if (_cam_result_ready) {
            _cam_result_ready    = false;
            distraction_detected = _cam_distracted && (_state == State::Focus);
        }
    }
    if (distraction_detected) {
        on_distraction();
    }

    // ── 2. State-machine transitions ──────────────────────────────────────────
    if (_state == State::Focus || _state == State::Break) {
        uint32_t elapsed = GetHAL().millis() - _session_start_ms;
        if (_state == State::Focus && elapsed >= FOCUS_MS) {
            _pomodoro_count++;
            start_break();
        } else if (_state == State::Break && elapsed >= BREAK_MS) {
            start_focus();
        }
    }

    // ── 3. Restore green LEDs after distraction flash ────────────────────────
    if (_distraction_flash_until > 0 && GetHAL().millis() > _distraction_flash_until) {
        _distraction_flash_until = 0;
        if (_state == State::Focus) {
            set_leds(0, 180, 60);
        }
    }

    // ── 4. All LVGL + StackChan rendering under a single lock ─────────────────
    {
        LvglLockGuard lock;

        update_head_shake();
        update_ui();
        GetStackChan().update();
    }

    view::update_home_indicator();
    view::update_status_bar();
}

void AppStudyBuddy::onClose()
{
    mclog::tagInfo(TAG, "on close");

    _cam_running = false;
    if (_cam_thread.joinable()) {
        _cam_thread.join();
    }

    {
        LvglLockGuard lock;

        _btn_action.reset();
        _lbl_dist.reset();
        _bot_bar.reset();
        _lbl_timer.reset();
        _lbl_state.reset();
        _top_bar.reset();

        GetStackChan().resetAvatar();

        view::destroy_home_indicator();
        view::destroy_status_bar();
    }
}

/* -------------------------------------------------------------------------- */
/*  State transitions                                                           */
/* -------------------------------------------------------------------------- */

void AppStudyBuddy::start_focus()
{
    mclog::tagInfo(TAG, "start focus (pomodoro #{})", _pomodoro_count + 1);

    // Stop any running camera thread before starting a new one
    _cam_running = false;
    if (_cam_thread.joinable()) {
        _cam_thread.join();
    }

    _state                   = State::Focus;
    _session_start_ms        = GetHAL().millis();
    _distraction_count       = 0;
    _distraction_flash_until = 0;
    _shake_phase             = 0;

    GetStackChan().addModifier(
        std::make_unique<TimedEmotionModifier>(avatar::Emotion::Happy, 3000));
    GetStackChan().addModifier(
        std::make_unique<TimedSpeechModifier>("Los geht's!", 2500));

    set_leds(0, 180, 60);

    _cam_running = true;
    _cam_thread  = std::thread([this]() { camera_worker(); });
}

void AppStudyBuddy::start_break()
{
    mclog::tagInfo(TAG, "start break");

    _cam_running = false;
    if (_cam_thread.joinable()) {
        _cam_thread.join();
    }

    _state            = State::Break;
    _session_start_ms = GetHAL().millis();

    GetStackChan().addModifier(
        std::make_unique<TimedEmotionModifier>(avatar::Emotion::Happy, 4000));
    GetStackChan().addModifier(
        std::make_unique<TimedSpeechModifier>("Super! Kurze Pause!", 3500));

    set_leds(40, 80, 220);
}

void AppStudyBuddy::go_idle()
{
    mclog::tagInfo(TAG, "go idle");

    _cam_running = false;
    if (_cam_thread.joinable()) {
        _cam_thread.join();
    }

    _state                   = State::Idle;
    _pomodoro_count          = 0;
    _distraction_count       = 0;
    _distraction_flash_until = 0;
    _shake_phase             = 0;

    if (GetStackChan().hasAvatar()) {
        GetStackChan().avatar().setEmotion(avatar::Emotion::Neutral);
        GetStackChan().avatar().clearSpeech();
    }

    set_leds(50, 50, 50);
}

/* -------------------------------------------------------------------------- */
/*  Reactions                                                                   */
/* -------------------------------------------------------------------------- */

void AppStudyBuddy::on_distraction()
{
    _distraction_count++;
    mclog::tagInfo(TAG, "distraction #{}", _distraction_count);

    _distraction_flash_until = GetHAL().millis() + 4000;
    set_leds(200, 20, 20);

    if (_distraction_count >= DISTRACTION_LIMIT) {
        GetStackChan().addModifier(
            std::make_unique<TimedEmotionModifier>(avatar::Emotion::Angry, 3500));
        GetStackChan().addModifier(
            std::make_unique<TimedSpeechModifier>("Mach eine Pause!", 3500));
    } else {
        GetStackChan().addModifier(
            std::make_unique<TimedEmotionModifier>(avatar::Emotion::Sad, 3000));
        GetStackChan().addModifier(
            std::make_unique<TimedSpeechModifier>("Weitermachen!", 2500));
    }

    if (_shake_phase == 0) {
        _shake_phase = 1;
    }
}

void AppStudyBuddy::update_head_shake()
{
    if (_shake_phase == 0) return;
    auto& motion = GetStackChan().motion();
    if (motion.isMoving()) return;

    switch (_shake_phase) {
        case 1: motion.moveWithSpeed(-350, 200, 700); _shake_phase = 2; break;
        case 2: motion.moveWithSpeed( 350, 200, 700); _shake_phase = 3; break;
        case 3: motion.moveWithSpeed(-350, 200, 700); _shake_phase = 4; break;
        case 4: motion.goHome(500);                   _shake_phase = 0; break;
    }
}

/* -------------------------------------------------------------------------- */
/*  Camera worker (background thread)                                           */
/* -------------------------------------------------------------------------- */

void AppStudyBuddy::camera_worker()
{
    // Initial delay before first check
    for (int i = 0; i < 50 && _cam_running; i++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    while (_cam_running) {
        auto* camera = hal_bridge::board_get_camera();
        if (camera) {
            std::string result = camera->Explain(
                "Look at the image. Is the person visible and focused on studying or working? "
                "Or are they distracted (looking away, on their phone, absent, or not visible)? "
                "Reply with exactly one word: 'focused' or 'distracted'.");

            mclog::tagInfo(TAG, "camera result: {}", result.c_str());

            std::lock_guard<std::mutex> lk(_cam_mutex);
            // Only flag as distracted on an explicit "distracted" response
            _cam_distracted   = (result.find("distracted") != std::string::npos);
            _cam_result_ready = true;
        } else {
            mclog::tagInfo(TAG, "no camera available, skipping check");
        }

        // Wait for the next interval (check _cam_running every 100 ms)
        for (int i = 0; i < (int)(CAMERA_INTERVAL_MS / 100) && _cam_running; i++) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
}

/* -------------------------------------------------------------------------- */
/*  UI update                                                                   */
/* -------------------------------------------------------------------------- */

void AppStudyBuddy::update_ui()
{
    switch (_state) {
        case State::Idle:
            _lbl_state->setText("BEREIT");
            _lbl_state->setTextColor(lv_color_hex(0xAAAAAA));
            _lbl_timer->setText("--:--");
            _btn_action->label().setText("Starten");
            break;

        case State::Focus:
            _lbl_state->setText("FOKUS");
            _lbl_state->setTextColor(lv_color_hex(0x00DD55));
            _lbl_timer->setText(format_remaining().c_str());
            _btn_action->label().setText("Beenden");
            break;

        case State::Break:
            _lbl_state->setText("PAUSE");
            _lbl_state->setTextColor(lv_color_hex(0x5599FF));
            _lbl_timer->setText(format_remaining().c_str());
            _btn_action->label().setText("Beenden");
            break;
    }

    char buf[52];
    if (_pomodoro_count > 0) {
        snprintf(buf, sizeof(buf), "Ablenk.: %d   Tomaten: %d",
                 _distraction_count, _pomodoro_count);
    } else {
        snprintf(buf, sizeof(buf), "Ablenkungen: %d", _distraction_count);
    }
    _lbl_dist->setText(buf);
}

/* -------------------------------------------------------------------------- */
/*  Helpers                                                                     */
/* -------------------------------------------------------------------------- */

void AppStudyBuddy::set_leds(uint8_t r, uint8_t g, uint8_t b)
{
    GetStackChan().leftNeonLight().setColor(r, g, b);
    GetStackChan().leftNeonLight().setDuration(0.6f);
    GetStackChan().rightNeonLight().setColor(r, g, b);
    GetStackChan().rightNeonLight().setDuration(0.6f);
}

std::string AppStudyBuddy::format_remaining() const
{
    uint32_t total   = (_state == State::Focus) ? FOCUS_MS : BREAK_MS;
    uint32_t elapsed = GetHAL().millis() - _session_start_ms;
    uint32_t left    = (elapsed < total) ? (total - elapsed) : 0;

    char buf[8];
    snprintf(buf, sizeof(buf), "%02u:%02u", left / 60000, (left % 60000) / 1000);
    return std::string(buf);
}
