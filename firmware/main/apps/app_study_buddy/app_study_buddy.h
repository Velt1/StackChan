/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include <mooncake.h>
#include <smooth_lvgl.hpp>
#include <uitk/short_namespace.hpp>
#include <memory>
#include <mutex>
#include <atomic>
#include <thread>
#include <string>

class AppStudyBuddy : public mooncake::AppAbility {
public:
    AppStudyBuddy();

    void onCreate() override;
    void onOpen() override;
    void onRunning() override;
    void onClose() override;

private:
    enum class State { Idle, Focus, Break };

    static constexpr uint32_t FOCUS_MS           = 25 * 60 * 1000;
    static constexpr uint32_t BREAK_MS           = 5 * 60 * 1000;
    static constexpr uint32_t CAMERA_INTERVAL_MS = 30 * 1000;
    static constexpr int      DISTRACTION_LIMIT  = 3;

    State    _state             = State::Idle;
    uint32_t _session_start_ms  = 0;
    int      _distraction_count = 0;
    int      _pomodoro_count    = 0;

    // Camera check in background thread
    std::thread      _cam_thread;
    std::mutex       _cam_mutex;
    std::atomic_bool _cam_running{false};
    bool             _cam_result_ready = false;
    bool             _cam_distracted   = false;

    // LED distraction flash: restore green after this tick
    uint32_t _distraction_flash_until = 0;

    // Head shake: phases 0=idle 1-4=animating
    int _shake_phase = 0;

    // LVGL overlay widgets (created in onOpen, destroyed in onClose)
    std::unique_ptr<uitk::lvgl_cpp::Container> _top_bar;
    std::unique_ptr<uitk::lvgl_cpp::Label>     _lbl_state;
    std::unique_ptr<uitk::lvgl_cpp::Label>     _lbl_timer;
    std::unique_ptr<uitk::lvgl_cpp::Container> _bot_bar;
    std::unique_ptr<uitk::lvgl_cpp::Label>     _lbl_dist;
    std::unique_ptr<uitk::lvgl_cpp::Button>    _btn_action;

    void start_focus();
    void start_break();
    void go_idle();
    void on_distraction();
    void update_head_shake();
    void camera_worker();
    void update_ui();
    void set_leds(uint8_t r, uint8_t g, uint8_t b);
    std::string format_remaining() const;
};
