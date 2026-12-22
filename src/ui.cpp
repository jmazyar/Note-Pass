#include "ui.h"

#include "pathutil.h"
#include "platform.h"

#include <FL/Fl.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Preferences.H>
#include <FL/Fl_RGB_Image.H>
#include <FL/Fl_Secret_Input.H>
#include <FL/fl_draw.H>
#include <FL/platform.H>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>

#if defined(_WIN32)
#  include <dwmapi.h>
#elif defined(__APPLE__)
#  include <objc/message.h>
#  include <objc/runtime.h>
#endif

namespace np::ui {
namespace {

// ── Colours ──────────────────────────────────────────────────────────────

// Palette entries used by all widgets. Changing an entry recolours them.
constexpr Fl_Color kAccent = FL_FREE_COLOR, kAccentText = FL_FREE_COLOR + 1, kBorder = FL_FREE_COLOR + 2,
                   kDim = FL_FREE_COLOR + 3, kButton = FL_FREE_COLOR + 4, kPressed = FL_FREE_COLOR + 5,
                   kError = FL_FREE_COLOR + 6, kSelection = FL_FREE_COLOR + 7, kLine = FL_FREE_COLOR + 8;

// Accent colour for the light and for the dark theme. A colour style also
// tints the buttons and the line above the status bar; the windows stay grey.
struct Style {
    const char *name;
    unsigned accent, dark_accent;
};
constexpr Style kStyles[kColorStyles] = {
    {"Default", 0x005FB8, 0x60CDFF}, {"Blue", 0x0060B8, 0x6FC3FF},   {"Teal", 0x006F7A, 0x6ED1DC},
    {"Green", 0x007628, 0x76D986},   {"Orange", 0xA63700, 0xFF9B55}, {"Pink", 0xB00065, 0xFF7EC3},
    {"Purple", 0x6C3EBF, 0xC8A2FF},
};

// Fonts for the note, all installed with the system. The first is the default.
struct NoteFont {
    const char *label, *name;  // name: as FLTK expects it on this system
};
constexpr NoteFont kFonts[] = {
#if defined(_WIN32)
    {"Arial", " Arial"},       {"Segoe UI", " Segoe UI"},   {"Verdana", " Verdana"},
    {"Tahoma", " Tahoma"},     {"Consolas", " Consolas"},   {"Lucida Console", " Lucida Console"},
#elif defined(__APPLE__)
    {"Helvetica", "Helvetica"}, {"Verdana", "Verdana"}, {"Menlo", "Menlo-Regular"}, {"Monaco", "Monaco"},
#else
    {"Sans", "Sans"}, {"Serif", "Serif"}, {"Monospace", "Monospace"},
#endif
};
constexpr int kFontCount = sizeof kFonts / sizeof *kFonts;

bool g_dark = false;

Fl_Color rgb(unsigned v) {
    return fl_rgb_color(static_cast<uchar>(v >> 16), static_cast<uchar>(v >> 8), static_cast<uchar>(v));
}

// The window frame is drawn by the system; Windows needs to be told to use
// its dark one.
void match_title_bar([[maybe_unused]] Fl_Window *window) {
#if defined(_WIN32)
    if (!window->shown()) return;
    const BOOL dark = g_dark;
    DwmSetWindowAttribute(fl_xid(window), 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
#endif
}

// ── Widgets ──────────────────────────────────────────────────────────────

constexpr Fl_Boxtype kFieldBox = FL_FREE_BOXTYPE;
constexpr int kTextSize = 13, kSmallText = 12, kControlHeight = 31;

void draw_rounded(int x, int y, int w, int h, Fl_Color fill, Fl_Color border) {
    // Circles in the corners: FLTK's own rounded boxes look cut off on Windows.
    const auto shape = [](int x, int y, int w, int h, int size) {
        for (const int left : {x, x + w - size})
            for (const int top : {y, y + h - size}) fl_pie(left, top, size, size, 0, 360);
        fl_rectf(x + size / 2, y, w - size, h);
        fl_rectf(x, y + size / 2, w, h - size);
    };
    fl_push_clip(x, y, w, h);
    fl_color(border);
    shape(x, y, w, h, 10);
    if (fill != border) {
        fl_color(fill);
        shape(x + 1, y + 1, w - 2, h - 2, 8);
    }
    fl_pop_clip();
}

void draw_button_box(int x, int y, int w, int h, Fl_Color c) {
    draw_rounded(x, y, w, h, c, c == kAccent ? c : kBorder);
}

void draw_field_box(int x, int y, int w, int h, Fl_Color c) {
    fl_color(c);
    fl_rectf(x, y, w, h);
}

class Button : public Fl_Button {
public:
    Button(const char *text, std::function<void()> action, bool primary = false)
        : Fl_Button(0, 0, 0, 0), action_(std::move(action)) {
        copy_label(text);
        labelsize(kTextSize);
        selection_color(kPressed);
        set_primary(primary);
        callback([](Fl_Widget *self, void *) { static_cast<Button *>(self)->action_(); });
    }
    void set_primary(bool primary) {
        color(primary ? kAccent : kButton);
        labelcolor(primary ? kAccentText : FL_FOREGROUND_COLOR);
        redraw();
    }
    void draw() override {
        fl_rectf(x(), y(), w(), h(), parent()->color());  // the smooth corners need a clean background
        Fl_Button::draw();
    }
    int wanted_width() const {
        int width = 0, height = 0;
        fl_font(labelfont(), labelsize());
        fl_measure(label(), width, height);
        return width + 26;
    }

private:
    std::function<void()> action_;
};

class PasswordField : public Fl_Secret_Input {
public:
    explicit PasswordField(const std::string &hint) : Fl_Secret_Input(0, 0, 0, 0), hint_(hint) {
        box(kFieldBox);
        color(FL_BACKGROUND2_COLOR);
        textsize(kTextSize);
        cursor_color(FL_FOREGROUND_COLOR);
        selection_color(kSelection);
        when(FL_WHEN_ENTER_KEY_ALWAYS);
    }
    void draw() override {
        Fl_Secret_Input::draw();
        if (size() == 0) {
            fl_font(textfont(), textsize());
            fl_color(kDim);
            fl_draw(hint_.c_str(), x() + 11, y(), w() - 15, h(), FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        }
        fl_color(Fl::focus() == this ? kAccent : kBorder);
        fl_rectf(x(), y() + h() - 2, w(), 2);
    }
    int handle(int event) override {
        const int used = Fl_Secret_Input::handle(event);
        if (event == FL_FOCUS || event == FL_UNFOCUS || event == FL_KEYBOARD || event == FL_PASTE) redraw();
        return used;
    }

private:
    std::string hint_;
};

class CheckBox : public Fl_Check_Button {
public:
    CheckBox(const char *text, bool &value, std::function<void()> &changed)
        : Fl_Check_Button(0, 0, 0, 0, text), value_(value), changed_(changed) {
        this->value(value);
        labelsize(kTextSize);
        callback([](Fl_Widget *w, void *) {
            auto *self = static_cast<CheckBox *>(w);
            self->value_ = self->Fl_Check_Button::value() != 0;
            self->changed_();
        });
    }
    void draw() override {
        const int size = 17, top = y() + (h() - size) / 2;
        const bool on = Fl_Check_Button::value() != 0, active = active_r() != 0;
        fl_color(FL_BACKGROUND_COLOR);
        fl_rectf(x(), y(), w(), h());
        const Fl_Color fill = on ? (active ? kAccent : kDim) : kButton;
        draw_rounded(x(), top, size, size, fill, Fl::focus() == this ? FL_FOREGROUND_COLOR : on ? fill : kBorder);
        if (on) {
            fl_color(kAccentText);
            fl_line_style(FL_SOLID, 2);
            fl_line(x() + 4, top + 8, x() + 7, top + 11, x() + 13, top + 5);
            fl_line_style(0);
        }
        fl_font(labelfont(), labelsize());
        fl_color(active ? FL_FOREGROUND_COLOR : kDim);
        fl_draw(label(), x() + size + 9, y(), w(), h(), FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    }

private:
    bool &value_;
    std::function<void()> &changed_;
};

class Choice : public Fl_Choice {
public:
    Choice(const std::vector<const char *> &names, int &value, std::function<void()> &changed)
        : Fl_Choice(0, 0, 0, 0), value_(value), changed_(changed) {
        for (const char *name : names) add(name);
        // A note from another system may name a font this one does not have.
        this->value(std::clamp(value, 0, size() - 2));
        color(kButton);
        textsize(kTextSize);
        selection_color(kAccent);
        callback([](Fl_Widget *w, void *) {
            auto *self = static_cast<Choice *>(w);
            self->value_ = self->Fl_Choice::value();
            self->changed_();
        });
    }
    void draw() override {
        fl_rectf(x(), y(), w(), h(), parent()->color());
        draw_rounded(x(), y(), w(), h(), kButton, Fl::focus() == this ? kAccent : kBorder);
        fl_font(textfont(), textsize());
        fl_color(FL_FOREGROUND_COLOR);
        fl_draw(text(), x() + 10, y(), w() - 30, h(), FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        const int cx = x() + w() - 16, cy = y() + h() / 2;
        fl_line_style(FL_SOLID, 2);
        fl_line(cx - 4, cy - 2, cx, cy + 2, cx + 4, cy - 2);
        fl_line_style(0);
    }

private:
    int &value_;
    std::function<void()> &changed_;
};

// ── Window layout ────────────────────────────────────────────────────────

// "@" starts a drawn symbol in FLTK labels; show it as it is.
std::string plain(std::string text) {
    for (std::size_t at = 0; (at = text.find('@', at)) != std::string::npos; at += 2) text.insert(at, 1, '@');
    return text;
}

// Places widgets below each other, as high as their text needs.
struct Column {
    int x, w, y;

    Fl_Box *text(const std::string &text, int size, bool bold = false, Fl_Align align = FL_ALIGN_LEFT) {
        auto *box = new Fl_Box(x, y, w, 0);
        box->copy_label(plain(text).c_str());
        box->labelsize(size);
        if (bold) box->labelfont(FL_HELVETICA_BOLD);
        box->align(align | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        box->size(w, text_height(box));
        y += box->h();
        return box;
    }
    int text_height(const Fl_Box *box) const {
        int width = w, height = 0;
        fl_font(box->labelfont(), box->labelsize());
        fl_measure(box->label(), width, height);
        return height + 2;
    }
    void widget(Fl_Widget *widget, int height) {
        widget->resize(x, y, w, height);
        y += height;
    }
    void line() {
        auto *box = new Fl_Box(FL_FLAT_BOX, x, y + 8, w, 1, "");
        box->color(kBorder);
        y += 17;
    }
    // Label on the left, control on the right.
    void row(const char *text, Fl_Widget *control, int control_width) {
        auto *label = new Fl_Box(x, y, w - control_width, kControlHeight, text);
        label->labelsize(kTextSize);
        label->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        control->resize(x + w - control_width, y, control_width, kControlHeight);
        y += kControlHeight + 8;
    }
    // Right-aligned buttons; the first one is leftmost.
    void buttons(const std::vector<Button *> &list) {
        int left = x + w;
        for (auto it = list.rbegin(); it != list.rend(); ++it) {
            const int width = std::max((*it)->wanted_width(), 72);
            left -= width;
            (*it)->resize(left, y, width, kControlHeight);
            left -= 8;
        }
        y += kControlHeight;
    }
};

void centre(Fl_Window *window) {
    int x, y, w, h;
    const Fl_Window *over = window->modal() ? Fl::first_window() : nullptr;
    if (over) {
        x = over->x(), y = over->y(), w = over->w(), h = over->h();
    } else {
        Fl::screen_work_area(x, y, w, h);
    }
    window->position(std::max(0, x + (w - window->w()) / 2), std::max(0, y + (h - window->h()) / 2));
}

// Shows a modal window and waits until it is closed.
void run_modal(Fl_Window &window) {
    window.set_modal();
    centre(&window);
    window.show();
    match_title_bar(&window);
    while (window.shown()) Fl::wait();
}

// A question or message with buttons. Enter picks the first button, Esc the
// last one. Returns the index of the chosen button.
int ask(const std::string &title, const std::string &text, const std::vector<std::string> &choices) {
    Fl_Double_Window window(380, 100, "NotePass");
    int answer = static_cast<int>(choices.size()) - 1;
    Column column{20, 340, 18};
    column.text(title, 16, true);
    column.y += 6;
    column.text(text, kTextSize);
    column.y += 14;
    std::vector<Button *> buttons;
    for (std::size_t i = 0; i < choices.size(); ++i)
        buttons.push_back(new Button(choices[i].c_str(), [&window, &answer, i] {
            answer = static_cast<int>(i);
            window.hide();
        }, i == 0));
    buttons.front()->shortcut(FL_Enter);
    column.buttons(buttons);
    window.end();
    window.size(380, column.y + 18);
    buttons.front()->take_focus();
    run_modal(window);
    return answer;
}

}  // namespace

// ── Setup ────────────────────────────────────────────────────────────────

// "• Bank.exe": the program's file name, so that two notepads can be told apart.
// The windows show it from kTitle on while there is nothing to save. Set once,
// so the title changes only when it has to, not on every key.
static char g_title[132];  // empty: takes no room in the program file
constexpr int kTitle = 4;  // after "• "

void init(const char *program_path) {
    const char *name = program_path;
    for (const char *p = program_path; *p; ++p)
        if (*p == '/' || *p == '\\') name = p + 1;
    std::size_t n = std::strlen(name);
    if (n == 0 || n >= sizeof g_title - kTitle) name = "NotePass", n = 8;
    std::memcpy(g_title, "\xE2\x80\xA2 ", kTitle);
    std::memcpy(g_title + kTitle, name, n + 1);
    // FLTK would otherwise create a preferences file for its own options
    // (fltk.org/fltk.prefs in the user's settings folder). NotePass leaves no traces.
    Fl_Preferences::file_access(Fl_Preferences::NONE);
    Fl::lock();  // enables post() from other threads
    for (int i = 0; i < kFontCount; ++i) Fl::set_font(FL_FREE_FONT + i, kFonts[i].name);
    Fl::set_boxtype(FL_UP_BOX, draw_button_box, 2, 2, 4, 4);
    Fl::set_boxtype(FL_DOWN_BOX, FL_UP_BOX);
    Fl::set_boxtype(kFieldBox, draw_field_box, 8, 0, 16, 2);
    Fl::scrollbar_size(12);
    Fl::keyboard_screen_scaling(0);  // Ctrl +/- does not zoom the windows
    Fl_Window::default_xclass("NotePass");
#if defined(_WIN32)
    const HICON icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
    Fl_Window::default_icons(icon, icon);
#elif !defined(__APPLE__)
#  include "icon.inc"
    static uchar rgba[sizeof pixels * 4];
    for (std::size_t i = 0; i < sizeof rgba; ++i) rgba[i] = colors[pixels[i / 4]][i % 4];
    static const Fl_RGB_Image icon(rgba, 48, 48, 4);
    Fl_Window::default_icon(&icon);
#endif
    apply_style({});
}

void apply_style(const Settings &settings) {
    g_dark = settings.theme == 2 || (settings.theme == 0 && system_prefers_dark());
    const Style &style = kStyles[std::clamp(settings.color, 0, kColorStyles - 1)];
    const uchar grey = g_dark ? 0x2C : 0xF0;
    Fl::background(grey, grey, grey);
    auto set = [](Fl_Color index, unsigned light, unsigned dark) {
        Fl::set_color(index, rgb(g_dark ? dark : light));
    };
    set(FL_FOREGROUND_COLOR, 0x1A1A1A, 0xF2F2F2);
    set(FL_BACKGROUND2_COLOR, 0xFFFFFF, 0x1E1E1E);
    set(kAccent, style.accent, style.dark_accent);
    set(kAccentText, 0xFFFFFF, 0x000000);
    set(kDim, 0x707070, 0xA0A0A0);
    set(kButton, 0xFFFFFF, 0x3C3C3C);
    set(kError, 0xC42B1C, 0xFF8A80);
    Fl::set_color(kBorder, fl_color_average(FL_FOREGROUND_COLOR, FL_BACKGROUND_COLOR, 0.18f));
    Fl::set_color(kLine, Fl::get_color(kBorder));
    if (settings.color > 0) {
        Fl::set_color(kButton, fl_color_average(kAccent, kButton, g_dark ? 0.2f : 0.1f));
        Fl::set_color(kLine, fl_color_average(kAccent, FL_BACKGROUND_COLOR, 0.7f));
    }
    Fl::set_color(kPressed, fl_color_average(FL_FOREGROUND_COLOR, kButton, 0.15f));
    Fl::set_color(kSelection, fl_color_average(kAccent, FL_BACKGROUND2_COLOR, 0.35f));
    for (Fl_Window *w = Fl::first_window(); w; w = Fl::next_window(w)) match_title_bar(w);
    Fl::redraw();
}

void post(std::function<void()> fn) {
    auto *copy = new std::function<void()>(std::move(fn));
    Fl::awake([](void *data) {
        std::unique_ptr<std::function<void()>> call(static_cast<std::function<void()> *>(data));
        (*call)();
    }, copy);
}

void show_message(const std::string &title, const std::string &text) { ask(title, text, {"Close"}); }

CloseChoice ask_save_changes() {
    return static_cast<CloseChoice>(ask("Save changes before closing?", "Unsaved changes will be lost.",
                                        {"Save", "Don't save", "Cancel"}));
}

// ── Password windows ─────────────────────────────────────────────────────

PasswordForm::PasswordForm(Content content)
    : Fl_Double_Window(380, 100, g_title + kTitle), content_(std::move(content)) {
    Column column{24, 332, 22};
    column.text(content_.title, 17, true, FL_ALIGN_CENTER);
    column.y += 10;
    for (const auto &text : content_.texts) {
        column.text(text, kTextSize, false, FL_ALIGN_CENTER);
        column.y += 10;
    }
    if (!content_.warning.empty()) {
        column.text(content_.warning, kTextSize, true, FL_ALIGN_CENTER);
        column.y += 10;
    }
    for (const auto &hint : content_.fields) {
        auto *field = new PasswordField(hint);
        field->callback([](Fl_Widget *w, void *self) { static_cast<PasswordForm *>(self)->next_field(w); }, this);
        column.widget(field, 33);
        column.y += 10;
        fields_.push_back(field);
    }
    // Shows what was typed, to help with typing; clicking it leaves the cursor in its field.
    auto *reveal = new CheckBox("Show password", show_, show_changed_);
    reveal->clear_visible_focus();
    show_changed_ = [this] {
        for (auto *field : fields_) {
            field->type(show_ ? FL_NORMAL_INPUT : FL_SECRET_INPUT);
            field->redraw();
        }
    };
    column.y -= 4;
    column.widget(reveal, 24);
    column.y += 10;
    auto *button = new Button(content_.button.c_str(), [this] { submit(); }, true);
    button_ = button;
    if (content_.cancel) {
        column.buttons({button, new Button("Cancel", [this] { do_callback(); })});
        set_modal();
    } else {
        column.widget(button, 33);
    }
    base_height_ = column.y + 22;
    column.y += 10;
    error_ = column.text("", kSmallText, false, FL_ALIGN_CENTER);
    error_->labelcolor(kError);
    end();
    resizable(nullptr);
    size(w(), base_height_);
    callback([](Fl_Widget *w, void *) {
        auto *self = static_cast<PasswordForm *>(w);
        if (!self->busy_) self->hide();
    });
    centre(this);
    show();
    match_title_bar(this);
    fields_.front()->take_focus();
}

void PasswordForm::next_field(Fl_Widget *field) {
    auto it = std::find(fields_.begin(), fields_.end(), field);
    if (it != fields_.end() && it + 1 != fields_.end()) (*(it + 1))->take_focus();
    else submit();
}

void PasswordForm::submit() {
    if (busy_ || !on_submit) return;
    std::vector<std::string> values;
    for (auto *field : fields_) values.emplace_back(field->value());
    on_submit(std::move(values));
}

void PasswordForm::set_busy(const std::string &text) {
    busy_ = !text.empty();
    button_->copy_label(busy_ ? text.c_str() : content_.button.c_str());
    if (content_.cancel) {  // the longer text grows to the left
        const int right = button_->x() + button_->w();
        const int width = std::max(static_cast<Button *>(button_)->wanted_width(), 72);
        button_->resize(right - width, button_->y(), width, button_->h());
    }
    for (auto *field : fields_) busy_ ? field->deactivate() : field->activate();
    if (busy_) set_error("");
    else fields_.front()->take_focus();
    redraw();
}

void PasswordForm::set_error(const std::string &text, std::size_t field) {
    error_->copy_label(plain(text).c_str());
    int extra = 0;
    if (!text.empty()) {
        extra = Column{0, error_->w(), 0}.text_height(error_);
        error_->size(error_->w(), extra);
    }
    size(w(), base_height_ + extra);
    if (!text.empty()) {  // typing again replaces what was wrong
        fields_[field]->take_focus();
        fields_[field]->insert_position(fields_[field]->size(), 0);
    }
    redraw();
}

// ── Editor ───────────────────────────────────────────────────────────────

namespace {

class NoteEditor : public Fl_Text_Editor {
public:
    NoteEditor() : Fl_Text_Editor(0, 0, 0, 0) {
        box(FL_FLAT_BOX);
        color(FL_BACKGROUND2_COLOR);
        selection_color(kSelection);
        cursor_color(FL_FOREGROUND_COLOR);
        cursor_style(SIMPLE_CURSOR);
        add_key_binding('y', FL_COMMAND, kf_redo);  // besides Ctrl+Shift+Z
    }
    bool busy = false;

    int handle(int event) override {
        if (busy && (event == FL_KEYBOARD || event == FL_PASTE || event == FL_PUSH || event == FL_DND_ENTER)) return 1;
        if (event == FL_PUSH && Fl::event_button() == FL_RIGHT_MOUSE) {
            take_focus();
            context_menu();
            return 1;
        }
        return Fl_Text_Editor::handle(event);
    }

private:
    void context_menu() {
        const bool selected = buffer()->selected() != 0;
        auto state = [](bool enabled) { return enabled ? 0 : FL_MENU_INACTIVE; };
        const Fl_Menu_Item items[] = {
            {"Cut", 0, nullptr, nullptr, state(selected), 0, 0, kTextSize, 0},
            {"Copy", 0, nullptr, nullptr, state(selected), 0, 0, kTextSize, 0},
            {"Paste", 0, nullptr, nullptr, FL_MENU_DIVIDER, 0, 0, kTextSize, 0},
            {"Select all", 0, nullptr, nullptr, state(buffer()->length() > 0), 0, 0, kTextSize, 0},
            {nullptr, 0, nullptr, nullptr, 0, 0, 0, 0, 0},
        };
        static const Key_Func actions[] = {kf_cut, kf_copy, kf_paste, kf_select_all};
        if (const Fl_Menu_Item *item = items->popup(Fl::event_x(), Fl::event_y())) actions[item - items](0, this);
    }
};

constexpr int kMinWidth = 460, kMinHeight = 240;
constexpr int kFullToolbarWidth = 620;  // below this: no Undo and Redo buttons

Fl_Flex *make_row(Fl_Flex *parent, int height) {
    auto *row = new Fl_Flex(Fl_Flex::HORIZONTAL);
    row->box(FL_FLAT_BOX);
    parent->fixed(row, height);
    return row;
}

Button *add_button(Fl_Flex *row, const char *text, std::function<void()> action) {
    auto *button = new Button(text, std::move(action));
    button->clear_visible_focus();  // typing always goes to the note
    row->fixed(button, button->wanted_width());
    return button;
}

Fl_Box *add_text(int size, Fl_Align align) {
    auto *box = new Fl_Box(0, 0, 0, 0);
    box->labelsize(size);
    box->align(align | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
    return box;
}

}  // namespace

EditorWindow::EditorWindow(const std::string &text, const Settings &settings)
    : Fl_Double_Window(std::max(settings.window_width, kMinWidth), std::max(settings.window_height, kMinHeight), "NotePass") {
    layout_ = new Fl_Flex(0, 0, w(), h(), Fl_Flex::VERTICAL);

    toolbar_ = make_row(layout_, 43);
    toolbar_->margin(6, 6, 6, 6);
    toolbar_->gap(6);
    save_ = add_button(toolbar_, "Save", [this] { on_save(); });
    toolbar_->fixed(save_, 2 * static_cast<Button *>(save_)->wanted_width());
    undo_ = add_button(toolbar_, "Undo", [this] { Fl_Text_Editor::kf_undo(0, editor_); });
    redo_ = add_button(toolbar_, "Redo", [this] { Fl_Text_Editor::kf_redo(0, editor_); });
    new Fl_Box(0, 0, 0, 0);
    pin_ = add_button(toolbar_, "Keep on top", [this] { on_pin(); });
    add_button(toolbar_, "Password…", [this] { on_password(); });
    add_button(toolbar_, "Settings…", [this] { on_settings(); });
    toolbar_->end();

    auto *paper = new Fl_Flex(Fl_Flex::HORIZONTAL);
    paper->box(FL_FLAT_BOX);
    paper->color(FL_BACKGROUND2_COLOR);
    paper->margin(8, 8, 0, 4);
    auto *editor = new NoteEditor;
    editor_ = editor;
    paper->end();

    auto *line = new Fl_Box(FL_FLAT_BOX, 0, 0, 0, 0, nullptr);  // above the status bar
    line->color(kLine);
    layout_->fixed(line, 2);
    auto *status_bar = make_row(layout_, 24);
    status_bar->margin(10, 0, 10, 0);
    status_ = add_text(kSmallText, FL_ALIGN_LEFT);
    count_ = add_text(kSmallText, FL_ALIGN_RIGHT);
    status_bar->fixed(count_, 150);
    status_bar->end();
    layout_->end();
    end();
    resizable(layout_);
    fit_toolbar(w());
    size_range(kMinWidth, kMinHeight);

    // FLTK keeps the text as a C string: a zero byte would end the note there.
    // Windows line ends become "\n". One pass, also for a very large note.
    std::string clean;
    clean.reserve(text.size());  // no reallocation, so no copies are left to wipe
    for (std::size_t i = 0; i < text.size(); ++i)
        if (text[i] != '\0' && !(text[i] == '\r' && text[i + 1] == '\n')) clean += text[i];
    buffer_.canUndo(0);  // Undo must not be able to remove the loaded note
    buffer_.text(clean.c_str());
    buffer_.canUndo(1);
    buffer_.tab_distance(8);
    characters_ = static_cast<long>(utf8_length(clean));
    secure_wipe(clean);
    buffer_.add_modify_callback([](int pos, int inserted, int deleted, int, const char *deleted_text, void *self) {
        static_cast<EditorWindow *>(self)->text_changed(pos, inserted, deleted, deleted_text);
    }, this);
    editor_->buffer(&buffer_);
    apply(settings);

    callback([](Fl_Widget *w, void *) {
        if (Fl::event() == FL_SHORTCUT && Fl::event_key() == FL_Escape) return;  // Esc closes only dialogs
        auto *self = static_cast<EditorWindow *>(w);
        if (self->busy_text_.empty()) self->on_close();
    });
    refresh();
    centre(this);
    show();
    match_title_bar(this);
    keep_on_top(settings.on_top);
    editor_->take_focus();
}

EditorWindow::~EditorWindow() {
    Fl::remove_timeout(refresh_later, this);
    editor_->buffer(nullptr);  // the buffer is destroyed before the widgets
}

std::string EditorWindow::text() const {
    char *copy = buffer_.text();
    std::string text = copy;
    secure_wipe(copy, text.size());
    std::free(copy);
    return text;
}

void EditorWindow::text_changed(int pos, int inserted, int deleted, const char *deleted_text) {
    if (inserted == 0 && deleted == 0) return;
    if (deleted > 0 && deleted_text) characters_ -= static_cast<long>(utf8_length(deleted_text));
    if (inserted > 0) {
        char *added = buffer_.text_range(pos, pos + inserted);
        characters_ += static_cast<long>(utf8_length(added));
        secure_wipe(added, static_cast<std::size_t>(inserted));
        std::free(added);
    }
    modified_ = true;
    refresh();
    // FLTK updates its undo and redo lists only after reporting the change.
    if (!Fl::has_timeout(refresh_later, this)) Fl::add_timeout(0, refresh_later, this);
}

void EditorWindow::refresh_later(void *self) { static_cast<EditorWindow *>(self)->refresh(); }

void EditorWindow::set_modified(bool modified) {
    modified_ = modified;
    refresh();
}

void EditorWindow::set_status(const std::string &text, bool error) {
    status_text_ = text;
    status_error_ = error;
    refresh();
}

void EditorWindow::set_busy(const std::string &text) {
    busy_text_ = text;
    static_cast<NoteEditor *>(editor_)->busy = !text.empty();
    text.empty() ? toolbar_->activate() : toolbar_->deactivate();
    refresh();
    if (!Fl::modal()) editor_->take_focus();
    Fl::flush();
}

void EditorWindow::refresh() {
    const bool busy = !busy_text_.empty();
    const bool error = status_error_ && !busy;
    const std::string text = busy ? busy_text_ : modified_ && !error ? "Unsaved changes" : status_text_;
    status_->copy_label(plain(text).c_str());
    status_->labelcolor(error ? kError : FL_FOREGROUND_COLOR);
    count_->copy_label((std::to_string(characters_) + " characters").c_str());
    static_cast<Button *>(save_)->set_primary(modified_);
    buffer_.can_undo() ? undo_->activate() : undo_->deactivate();
    buffer_.can_redo() ? redo_->activate() : redo_->deactivate();
    const char *title = g_title + (modified_ ? 0 : kTitle);
    if (label() != title) label(title);  // not on every key: Windows redraws the title bar
    status_->parent()->redraw();
}

void EditorWindow::apply(const Settings &settings) {
    editor_->textfont(FL_FREE_FONT + std::clamp(settings.font, 0, kFontCount - 1));
    editor_->textsize(settings.font_size);
    editor_->wrap_mode(settings.word_wrap ? Fl_Text_Display::WRAP_AT_BOUNDS : Fl_Text_Display::WRAP_NONE, 0);
    editor_->redraw();
    keep_on_top(settings.on_top);
}

void EditorWindow::keep_on_top(bool on) {
    if (!shown() || on == on_top_) return;
    on_top_ = on;
    static_cast<Button *>(pin_)->set_primary(on);
#if defined(_WIN32)
    SetWindowPos(fl_xid(this), on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
#elif defined(__APPLE__)
    const long level = on ? 3 : 0;  // NSFloatingWindowLevel, NSNormalWindowLevel
    reinterpret_cast<void (*)(void *, SEL, long)>(objc_msgSend)(reinterpret_cast<void *>(fl_xid(this)),
                                                                sel_registerName("setLevel:"), level);
#else
    XEvent event{};
    event.xclient.type = ClientMessage;
    event.xclient.window = fl_xid(this);
    event.xclient.message_type = XInternAtom(fl_display, "_NET_WM_STATE", False);
    event.xclient.format = 32;
    event.xclient.data.l[0] = on;
    event.xclient.data.l[1] = static_cast<long>(XInternAtom(fl_display, "_NET_WM_STATE_ABOVE", False));
    event.xclient.data.l[3] = 1;  // sent by an application
    XSendEvent(fl_display, DefaultRootWindow(fl_display), False, SubstructureRedirectMask | SubstructureNotifyMask,
               &event);
#endif
}

void EditorWindow::store_size(Settings &settings) const {
    if (!visible() || maximize_active() || fullscreen_active()) return;
    settings.window_width = w();
    settings.window_height = h();
}

void EditorWindow::resize(int x, int y, int w, int h) {
    fit_toolbar(w);
    Fl_Double_Window::resize(x, y, w, h);
}

void EditorWindow::fit_toolbar(int width) {
    for (Fl_Widget *button : {undo_, redo_}) width >= kFullToolbarWidth ? button->show() : button->hide();
    toolbar_->layout();
}

int EditorWindow::handle(int event) {
    if (event == FL_SHORTCUT && busy_text_.empty() && Fl::event_command() && Fl::event_key() == 's')
        return on_save(), 1;
    return Fl_Double_Window::handle(event);
}

// ── Settings ─────────────────────────────────────────────────────────────

SettingsWindow::SettingsWindow(Settings &settings, const std::string &version, bool updates_supported)
    : Fl_Double_Window(400, 100, "Settings") {
    Column column{20, 360, 16};

    auto *size = new Fl_Group(0, 0, 110, kControlHeight);
    auto *value = new Fl_Box(32, 0, 46, kControlHeight);
    value->labelsize(kTextSize);
    value->copy_label(std::to_string(settings.font_size).c_str());
    auto change = [this, value, &settings](int by) {
        settings.font_size = std::clamp(settings.font_size + by, kMinFontSize, kMaxFontSize);
        value->copy_label(std::to_string(settings.font_size).c_str());
        value->parent()->redraw();
        on_change();
    };
    (new Button("−", [change] { change(-1); }))->resize(0, 0, 32, kControlHeight);
    (new Button("+", [change] { change(1); }))->resize(78, 0, 32, kControlHeight);
    size->end();
    column.row("Text size", size, 110);
    std::vector<const char *> fonts;
    for (const auto &font : kFonts) fonts.push_back(font.label);
    column.row("Font", new Choice(fonts, settings.font, on_change), 150);
    column.row("Theme", new Choice({"System", "Light", "Dark"}, settings.theme, on_change), 150);
    std::vector<const char *> names;
    for (const auto &style : kStyles) names.push_back(style.name);
    column.row("Color", new Choice(names, settings.color, on_change), 150);
    column.widget(new CheckBox("Wrap long lines", settings.word_wrap, on_change), 24);

    column.line();
    column.text("Keyboard shortcuts", kTextSize, true);
    column.y += 3;
#if defined(__APPLE__)
#  define KEY "Cmd+"
#else
#  define KEY "Ctrl+"
#endif
    static const char *const shortcuts[][2] = {
        {"Save", KEY "S"},
        {"Undo / redo", KEY "Z / " KEY "Y"},
        {"Select all", KEY "A"},
        {"Cut / copy / paste", KEY "X / " KEY "C / " KEY "V"},
        {"Close a dialog", "Esc"},
    };
#undef KEY
    for (const auto &[action, keys] : shortcuts) {
        const int top = column.y;
        column.text(action, kSmallText);
        column.y = top;
        column.text(keys, kSmallText, false, FL_ALIGN_RIGHT);
        column.y += 2;
    }

    column.line();
    column.text("NotePass " + version, kTextSize, true);
    column.y += 2;
    column.text("Your notes and settings are stored encrypted inside this program file.", kSmallText);
    column.y += 2;
    column.text("Built with C++ and FLTK by Javad Mazyar", kSmallText);
    column.y += 6;
    update_status_ = column.text("", kSmallText);
    update_status_->size(column.w, updates_supported ? 34 : 0);  // room for two lines
    column.y = update_status_->y() + update_status_->h() + 4;

    auto *close = new Button("Close", [this] { hide(); }, true);
    std::vector<Button *> buttons;
    if (updates_supported) buttons.push_back(new Button("Check for updates", [this] { on_check_update(); }));
    buttons.push_back(close);
    auto *update = new Button("Update", [this] {
        hide();
        on_update();
    }, true);
    update->resize(column.x, column.y, std::max(update->wanted_width(), 72), kControlHeight);
    update->hide();
    update_ = update;
    column.buttons(buttons);
    end();
    resizable(nullptr);
    this->size(w(), column.y + 16);
    set_modal();
    centre(this);
    show();
    match_title_bar(this);
    close->take_focus();
}

void SettingsWindow::set_update_status(const std::string &text) {
    update_status_->copy_label(plain(text).c_str());
    redraw();
}

void SettingsWindow::offer_update(const std::string &version) {
    set_update_status("NotePass " + version + " is available.");
    update_->show();
}

}  // namespace np::ui
