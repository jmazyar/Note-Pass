// The windows of NotePass, made with FLTK. No logic here: the windows show
// what they are told to and report what the user does (see app.cpp).
#pragma once

#include "vault.h"

#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Flex.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Text_Buffer.H>
#include <FL/Fl_Text_Editor.H>

#include <functional>
#include <string>
#include <vector>

namespace np::ui {

constexpr int kColorStyles = 7;
constexpr int kMinFontSize = 8, kMaxFontSize = 48, kDefaultFontSize = 14;

// Call once before creating windows.
void init();
// Light/dark theme and colour style. Open windows change at once.
void apply_style(const Settings &settings);
// Runs `fn` on the interface thread. May be called from any thread.
void post(std::function<void()> fn);

void show_message(const std::string &title, const std::string &text);

enum class CloseChoice { Save, Discard, Cancel };
CloseChoice ask_save_changes();

// A window with password fields: first start, unlock and change password.
class PasswordForm : public Fl_Double_Window {
public:
    struct Content {
        std::string title;
        std::vector<std::string> texts;
        std::string warning;              // shown in bold
        std::vector<std::string> fields;  // placeholder of each field
        std::string button;
        bool cancel = false;  // also a Cancel button, and modal
    };
    explicit PasswordForm(Content content);

    std::function<void(std::vector<std::string>)> on_submit;

    void set_busy(const std::string &text);  // empty = ready again
    // Shows the error and puts the cursor into the field to correct.
    void set_error(const std::string &text, std::size_t field = 0);

private:
    void submit();
    void next_field(Fl_Widget *field);

    Content content_;
    std::vector<Fl_Input *> fields_;
    Fl_Button *button_ = nullptr;
    Fl_Box *error_ = nullptr;
    int base_height_ = 0;
    bool busy_ = false;
    bool show_ = false;  // "Show password" ticked
    std::function<void()> show_changed_;
};

class EditorWindow : public Fl_Double_Window {
public:
    EditorWindow(const std::string &text, const Settings &settings);
    ~EditorWindow() override;

    std::function<void()> on_save, on_password, on_settings, on_close, on_pin;
    std::function<void(int)> on_font_size;  // changed with the keyboard

    std::string text() const;
    bool modified() const { return modified_; }
    void set_modified(bool modified);
    void set_status(const std::string &text, bool error = false);
    void set_busy(const std::string &text);  // empty = ready again

    void apply(const Settings &settings);       // font size, line wrapping, always on top
    void store_size(Settings &settings) const;  // unless maximized or minimized

    int handle(int event) override;
    void resize(int x, int y, int w, int h) override;

private:
    void refresh();
    static void refresh_later(void *self);
    void zoom(int size);
    void keep_on_top(bool on);
    void fit_toolbar(int width);
    void text_changed(int pos, int inserted, int deleted, const char *deleted_text);

    Fl_Text_Buffer buffer_;
    Fl_Text_Editor *editor_ = nullptr;
    Fl_Flex *layout_ = nullptr, *toolbar_ = nullptr;
    Fl_Button *save_ = nullptr, *undo_ = nullptr, *redo_ = nullptr, *pin_ = nullptr;
    Fl_Box *status_ = nullptr, *count_ = nullptr;
    Settings settings_;
    std::string status_text_, busy_text_;
    bool status_error_ = false, modified_ = false, on_top_ = false;
    long characters_ = 0;
};

class SettingsWindow : public Fl_Double_Window {
public:
    // `settings` is changed directly; `on_change` is called after each change.
    SettingsWindow(Settings &settings, const std::string &version, bool updates_supported);

    std::function<void()> on_change, on_check_update, on_update;
    void set_update_status(const std::string &text);
    void offer_update(const std::string &version);  // shows the Update button

private:
    Fl_Box *update_status_ = nullptr;
    Fl_Button *update_ = nullptr;
};

}  // namespace np::ui
