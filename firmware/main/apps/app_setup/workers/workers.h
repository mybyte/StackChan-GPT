/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include "common.h"
#include <smooth_lvgl.hpp>
#include <uitk/short_namespace.hpp>
#include <hal/hal.h>
#include <hal/utils/network_diagnostics/network_diagnostics.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>

namespace setup_workers {

/**
 * @brief
 *
 */
class WorkerBase {
public:
    virtual ~WorkerBase() = default;

    virtual void update()
    {
    }

    bool isDone() const
    {
        return _is_done;
    }

protected:
    bool _is_done = false;
};

class ActivationSetupWorker : public WorkerBase {
public:
    ActivationSetupWorker();

private:
    std::unique_ptr<uitk::lvgl_cpp::Container> panel_;
    std::unique_ptr<uitk::lvgl_cpp::Label> gate_label_, sensitivity_label_;
    std::unique_ptr<uitk::lvgl_cpp::Slider> gate_, sensitivity_;
    std::unique_ptr<uitk::lvgl_cpp::Button> save_;
};

class NetworkTestWorker : public WorkerBase {
public:
    NetworkTestWorker();
    ~NetworkTestWorker();
    void update() override;

private:
    network_diagnostics::NetworkDiagnostics _diagnostics;
    std::unique_ptr<uitk::lvgl_cpp::Container> _panel;
    std::unique_ptr<uitk::lvgl_cpp::Label> _title, _wifi, _xiaozhi, _m5stack;
    std::unique_ptr<uitk::lvgl_cpp::Button> _retry, _back;
    std::string _last_wifi, _last_xiaozhi, _last_m5stack;
    bool _retry_clicked = false;
    bool _back_clicked  = false;
};

/**
 * @brief
 *
 */
class ZeroCalibrationWorker : public WorkerBase {
public:
    ZeroCalibrationWorker();
    void update() override;

private:
    std::unique_ptr<WorkerBase> _page_tips;
    std::unique_ptr<WorkerBase> _page_calibration;
};

/**
 * @brief
 *
 */
class ServoTestWorker : public WorkerBase {
public:
    ServoTestWorker();
    void update() override;

private:
    std::unique_ptr<WorkerBase> _page_tips;
    std::unique_ptr<WorkerBase> _page_test;
    std::unique_ptr<WorkerBase> _page_done;
};

/**
 * @brief
 *
 */
class WifiSetupWorker : public WorkerBase {
public:
    WifiSetupWorker();
    ~WifiSetupWorker();
    void update() override;

private:
    enum class State {
        None,
        AppDownload,
        WaitAppConnection,
        TouchKeyboard,
        NameKeyboard,
        AppConnected,
        Done,
    };

    State _state      = State::AppDownload;
    State _last_state = State::None;

    uint32_t _last_tick = 0;
    bool _is_first_in   = false;

    AppConfigEvent _last_app_config_event = AppConfigEvent::None;
    int _app_config_signal_id             = -1;

    struct StateAppDownloadData {
        std::unique_ptr<uitk::lvgl_cpp::Container> panel;
        std::unique_ptr<uitk::lvgl_cpp::Label> title;
        std::unique_ptr<uitk::lvgl_cpp::Qrcode> qrcode_ios;
        std::unique_ptr<uitk::lvgl_cpp::Qrcode> qrcode_android;
        std::unique_ptr<uitk::lvgl_cpp::Label> label_ios;
        std::unique_ptr<uitk::lvgl_cpp::Label> label_android;
        std::unique_ptr<uitk::lvgl_cpp::Button> btn_next;
        std::unique_ptr<uitk::lvgl_cpp::Button> btn_keyboard;
        std::unique_ptr<uitk::lvgl_cpp::Button> btn_quit;
        std::unique_ptr<uitk::lvgl_cpp::Label> info;
        bool next_clicked     = false;
        bool keyboard_clicked = false;
        bool quit_clicked     = false;

        void reset()
        {
            panel.reset();
            title.reset();
            qrcode_ios.reset();
            qrcode_android.reset();
            label_ios.reset();
            label_android.reset();
            btn_next.reset();
            btn_keyboard.reset();
            btn_quit.reset();
            info.reset();
            next_clicked     = false;
            keyboard_clicked = false;
            quit_clicked     = false;
        }
    };
    StateAppDownloadData _state_app_download_data;

    struct StateWaitAppConnectionData {
        std::unique_ptr<uitk::lvgl_cpp::Container> panel;
        std::unique_ptr<uitk::lvgl_cpp::Button> btn_id;
        std::unique_ptr<uitk::lvgl_cpp::Button> btn_keyboard;
        std::unique_ptr<uitk::lvgl_cpp::Button> btn_skip;
        std::unique_ptr<uitk::lvgl_cpp::Label> info;
        bool keyboard_clicked = false;
        bool skip_clicked     = false;

        void reset()
        {
            panel.reset();
            btn_id.reset();
            btn_keyboard.reset();
            btn_skip.reset();
            info.reset();
            keyboard_clicked = false;
            skip_clicked     = false;
        }
    };
    StateWaitAppConnectionData _state_wait_app_connection_data;

    struct StateTouchKeyboardData {
        std::unique_ptr<uitk::lvgl_cpp::Container> panel;
        std::unique_ptr<uitk::lvgl_cpp::Label> label_status;
        std::unique_ptr<uitk::lvgl_cpp::TextArea> ta_ssid;
        std::unique_ptr<uitk::lvgl_cpp::TextArea> ta_password;
        std::unique_ptr<uitk::lvgl_cpp::Button> btn_connect;
        std::unique_ptr<uitk::lvgl_cpp::Button> btn_back;
        std::unique_ptr<uitk::lvgl_cpp::Button> btn_skip;
        lv_obj_t* keyboard    = nullptr;
        bool connect_clicked  = false;
        bool back_clicked     = false;
        bool skip_clicked     = false;

        void reset()
        {
            if (keyboard) {
                lv_obj_delete(keyboard);
                keyboard = nullptr;
            }
            ta_ssid.reset();
            ta_password.reset();
            btn_connect.reset();
            btn_back.reset();
            btn_skip.reset();
            label_status.reset();
            panel.reset();
            connect_clicked = false;
            back_clicked    = false;
            skip_clicked    = false;
        }
    };
    StateTouchKeyboardData _state_touch_keyboard_data;

    struct StateNameKeyboardData {
        std::unique_ptr<uitk::lvgl_cpp::Container> panel;
        std::unique_ptr<uitk::lvgl_cpp::Label> label_title;
        std::unique_ptr<uitk::lvgl_cpp::Label> label_subtitle;
        std::unique_ptr<uitk::lvgl_cpp::TextArea> ta_name;
        std::unique_ptr<uitk::lvgl_cpp::Button> btn_save;
        std::unique_ptr<uitk::lvgl_cpp::Button> btn_skip;
        lv_obj_t* keyboard = nullptr;
        bool save_clicked  = false;
        bool skip_clicked  = false;

        void reset()
        {
            if (keyboard) {
                lv_obj_delete(keyboard);
                keyboard = nullptr;
            }
            ta_name.reset();
            btn_save.reset();
            btn_skip.reset();
            label_subtitle.reset();
            label_title.reset();
            panel.reset();
            save_clicked = false;
            skip_clicked = false;
        }
    };
    StateNameKeyboardData _state_name_keyboard_data;

    struct StateDoneData {
        int reboot_count = 0;
    };
    StateDoneData _state_done_data;

    void update_state();
    void cleanup_ui();
    void switch_state(State newState);
};

/**
 * @brief
 *
 */
class RgbTestWorker : public WorkerBase {
public:
    RgbTestWorker();
    ~RgbTestWorker();

private:
    std::unique_ptr<uitk::lvgl_cpp::Container> _panel;
    std::vector<std::unique_ptr<uitk::lvgl_cpp::Button>> _buttons;
};

/**
 * @brief
 *
 */
class MicTestWorker : public WorkerBase {
public:
    MicTestWorker();
    ~MicTestWorker();
    void update() override;

private:
    void update_button_text();
    void update_button_state();
    void update_button_color();
    void update_waveform();

    std::unique_ptr<uitk::lvgl_cpp::Container> _panel;
    std::unique_ptr<uitk::lvgl_cpp::Chart> _chart_waveform;
    std::unique_ptr<uitk::lvgl_cpp::Button> _btn_test;
    std::unique_ptr<uitk::lvgl_cpp::Button> _btn_back;

    MicTestStatus _status        = MicTestStatus::Done;
    bool _test_flag              = false;
    bool _back_flag              = false;
    bool _is_testing             = false;
    int _waveform_series         = -1;
    uint8_t _original_volume     = 80;
    uint32_t _last_waveform_tick = 0;
    std::string _error_message;
    std::vector<int16_t> _waveform_frame;
};

/**
 * @brief
 *
 */
class StartupWorker : public WorkerBase {
public:
    class PageStartup {
    public:
        PageStartup();

        bool isSkipClicked() const
        {
            return _is_skip_clicked;
        }

        bool isStartClicked() const
        {
            return _is_start_clicked;
        }

    private:
        std::unique_ptr<uitk::lvgl_cpp::Container> _panel;
        std::unique_ptr<uitk::lvgl_cpp::Label> _info;
        std::unique_ptr<uitk::lvgl_cpp::Button> _btn_skip;
        std::unique_ptr<uitk::lvgl_cpp::Button> _btn_start;

        bool _is_skip_clicked  = false;
        bool _is_start_clicked = false;
    };

    StartupWorker();
    ~StartupWorker();
    void update() override;

private:
    std::unique_ptr<PageStartup> _page_startup;
    std::unique_ptr<ServoTestWorker> _worker_servo_test;
    std::unique_ptr<WifiSetupWorker> _worker_wifi;
};

/**
 * @brief
 *
 */
class FwVersionWorker : public WorkerBase {
public:
    FwVersionWorker();
    ~FwVersionWorker();
    void update() override;

private:
    uint32_t _last_tick = 0;
};

/**
 * @brief
 *
 */
class BrightnessSetupWorker : public WorkerBase {
public:
    BrightnessSetupWorker();
    ~BrightnessSetupWorker();
    void update() override;

private:
    std::unique_ptr<uitk::lvgl_cpp::Container> _panel;
    std::unique_ptr<uitk::lvgl_cpp::Label> _label_brightness;
    std::unique_ptr<uitk::lvgl_cpp::Slider> _slider;
    std::unique_ptr<uitk::lvgl_cpp::Button> _btn_confirm;
    uint8_t _original_brightness = 0;
    int32_t _target_brightness   = -1;
    bool _confirmed              = false;
};

/**
 * @brief
 *
 */
class VolumeSetupWorker : public WorkerBase {
public:
    VolumeSetupWorker();
    ~VolumeSetupWorker();
    void update() override;

private:
    std::unique_ptr<uitk::lvgl_cpp::Container> _panel;
    std::unique_ptr<uitk::lvgl_cpp::Label> _label_volume;
    std::unique_ptr<uitk::lvgl_cpp::Slider> _slider;
    std::unique_ptr<uitk::lvgl_cpp::Button> _btn_confirm;
    std::vector<uint8_t> _volume_levels;
    uint8_t _original_volume = 0;
    int32_t _target_volume   = -1;
    bool _confirmed          = false;
};

/**
 * @brief
 *
 */
class XiaozhiPowerSavingWorker : public WorkerBase {
public:
    XiaozhiPowerSavingWorker();
    void update() override;

private:
    void update_idle_label();

    std::unique_ptr<uitk::lvgl_cpp::Container> _panel;
    std::unique_ptr<uitk::lvgl_cpp::Container> _panel_idle_shutdown;
    std::unique_ptr<uitk::lvgl_cpp::Container> _panel_charging;
    std::unique_ptr<uitk::lvgl_cpp::Label> _label_idle_title;
    std::unique_ptr<uitk::lvgl_cpp::Label> _label_idle_value;
    std::unique_ptr<uitk::lvgl_cpp::Slider> _slider_idle_shutdown;
    std::unique_ptr<uitk::lvgl_cpp::Label> _label_charging_title;
    std::unique_ptr<uitk::lvgl_cpp::Switch> _switch_charging;
    std::unique_ptr<uitk::lvgl_cpp::Button> _btn_confirm;

    XiaozhiConfig_t _config;
    std::vector<uint32_t> _idle_shutdown_levels;
    int32_t _pending_idle_index = -1;
    bool _confirm_flag          = false;
};

/**
 * @brief
 *
 */
class OpenaiSetupWorker : public WorkerBase {
public:
    OpenaiSetupWorker();
    ~OpenaiSetupWorker();
    void update() override;

private:
    void refresh_labels();

    std::unique_ptr<uitk::lvgl_cpp::Container> _panel;
    std::unique_ptr<uitk::lvgl_cpp::Container> _card_info;
    std::unique_ptr<uitk::lvgl_cpp::Label> _label_title;
    std::unique_ptr<uitk::lvgl_cpp::Label> _label_key_status;
    std::unique_ptr<uitk::lvgl_cpp::Label> _label_url;
    std::unique_ptr<uitk::lvgl_cpp::Label> _label_fingerprint;
    std::unique_ptr<uitk::lvgl_cpp::Qrcode> _qrcode_portal;
    std::unique_ptr<uitk::lvgl_cpp::Button> _btn_voice;
    std::unique_ptr<uitk::lvgl_cpp::Button> _btn_model;
    std::unique_ptr<uitk::lvgl_cpp::Button> _btn_back;

    size_t _voice_index   = 0;
    size_t _model_index   = 0;
    uint32_t _last_poll   = 0;
    bool _voice_clicked   = false;
    bool _model_clicked   = false;
    bool _back_clicked    = false;
};

/**
 * @brief
 *
 */
class XiaozhiGeneralWorker : public WorkerBase {
public:
    XiaozhiGeneralWorker();
    void update() override;

private:
    void update_idle_motion_label();

    std::unique_ptr<uitk::lvgl_cpp::Container> _panel;
    std::unique_ptr<uitk::lvgl_cpp::Container> _panel_general;
    std::unique_ptr<uitk::lvgl_cpp::Container> _panel_startup;
    std::unique_ptr<uitk::lvgl_cpp::Label> _label_idle_motion_title;
    std::unique_ptr<uitk::lvgl_cpp::Label> _label_idle_motion_value;
    std::unique_ptr<uitk::lvgl_cpp::Slider> _slider_idle_motion;
    std::unique_ptr<uitk::lvgl_cpp::Label> _label_startup_title;
    std::unique_ptr<uitk::lvgl_cpp::Switch> _switch_start_ai_on_boot;
    std::unique_ptr<uitk::lvgl_cpp::Button> _btn_confirm;

    XiaozhiConfig_t _config;
    std::vector<uint8_t> _idle_motion_levels;
    int32_t _pending_idle_motion_index = -1;
    bool _confirm_flag                 = false;
};

/**
 * @brief
 *
 */
class TimezoneWorker : public WorkerBase {
public:
    TimezoneWorker();
    ~TimezoneWorker();
    void update() override;

private:
    std::unique_ptr<uitk::lvgl_cpp::Container> _panel;
    std::unique_ptr<uitk::lvgl_cpp::Roller> _roller;
    std::unique_ptr<uitk::lvgl_cpp::Button> _btn_confirm;
    std::unique_ptr<uitk::lvgl_cpp::Label> _label;
    bool _confirm_flag = false;
};

/**
 * @brief
 *
 */
class FactoryResetWorker : public WorkerBase {
public:
    FactoryResetWorker(std::function<bool()> beforeResetAction = {});
    ~FactoryResetWorker();
    void update() override;

private:
    std::unique_ptr<uitk::lvgl_cpp::Container> _panel;
    std::unique_ptr<uitk::lvgl_cpp::Label> _label_title;
    std::unique_ptr<uitk::lvgl_cpp::Label> _label_info;
    std::unique_ptr<uitk::lvgl_cpp::Button> _btn_cancel;
    std::unique_ptr<uitk::lvgl_cpp::Button> _btn_confirm;

    int _confirm_count = 0;
    bool _cancel_flag  = false;
    bool _confirm_flag = false;
    std::function<bool()> _before_reset_action;

    void update_ui();
};

/**
 * @brief
 *
 */
class AccountWorker : public WorkerBase {
public:
    class PanelInfo {
    public:
        PanelInfo(lv_obj_t* parent, int posY, std::string_view title, std::string_view info);

    private:
        std::unique_ptr<uitk::lvgl_cpp::Container> _panel;
        std::unique_ptr<uitk::lvgl_cpp::Label> _label_title;
        std::unique_ptr<uitk::lvgl_cpp::Label> _label_info;
    };

    class PageAccount {
    public:
        PageAccount(std::string_view username, std::string_view deviceName);

        bool isUnbindClicked() const
        {
            return _is_unbind_clicked;
        }

        bool isQuitClicked() const
        {
            return _is_quit_clicked;
        }

    private:
        std::unique_ptr<uitk::lvgl_cpp::Container> _panel;
        std::unique_ptr<uitk::lvgl_cpp::Label> _label_title;
        std::unique_ptr<PanelInfo> _panel_username;
        std::unique_ptr<PanelInfo> _panel_device_name;
        std::unique_ptr<uitk::lvgl_cpp::Button> _btn_unbind;
        std::unique_ptr<uitk::lvgl_cpp::Button> _btn_quit;

        bool _is_unbind_clicked = false;
        bool _is_quit_clicked   = false;
    };

    AccountWorker();
    ~AccountWorker();
    void update() override;

private:
    std::unique_ptr<PageAccount> _page_account;
    std::unique_ptr<FactoryResetWorker> _worker_reset;
};

}  // namespace setup_workers
