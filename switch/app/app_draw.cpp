// What's on screen. Everything is drawn again from what's known whenever something changes, so there's no screen state to get out of step
// with the work going on behind it.
#include "app_internal.h"

#include <cmath>

#include "../third_party/qrcodegen/qrcodegen.h"

namespace hbp {

using namespace app;

namespace {

struct Theme {
    Color background, card, raised, focus, text, dim, faint, line, accent, onAccent, warn, bad, scrim;
    /// What's taken on a bar of space: quieter than the accent colour, which is kept for what can be freed.
    Color used;
    /// A control of a few choices side by side, and the choice that's made, filled in.
    Color segmentBack, segmentOn;
};

const Theme DarkTheme = {
    {27, 29, 32},    {37, 40, 44},   {50, 54, 59},    {38, 52, 53},  {238, 240, 242}, {163, 170, 178}, {112, 119, 127},
    {52, 56, 61},    {45, 190, 172}, {8, 30, 27},     {232, 170, 66}, {238, 110, 94},  {0, 0, 0, 160},  {84, 90, 97},     {42, 45, 49}, {69, 75, 82},
};

const Theme LightTheme = {
    {240, 241, 243}, {255, 255, 255}, {226, 228, 232}, {222, 242, 239}, {28, 32, 36}, {88, 96, 104}, {136, 143, 150},
    {214, 217, 221}, {0, 134, 120},   {255, 255, 255}, {170, 110, 10},  {198, 56, 42}, {0, 0, 0, 110},  {172, 178, 185},  {226, 228, 232}, {255, 255, 255},
};

// Where each part of a row goes.
constexpr int TickX = 66;
constexpr int IconX = 92;
constexpr int IconSize = 60;
constexpr int TextX = 168;
constexpr int TextW = 500;
// "Saves at least" is far wider than the figures under it, so its column takes the room it needs, and the headings stand apart alike.
constexpr int NowRight = 780;
constexpr int AfterRight = 890;
constexpr int SavedRight = 1050;
constexpr int BarX = 1082;
constexpr int BarRight = 1234;

/// A rough idea of a length of time, which is all anyone can say about time left.
std::string roughTime(double seconds) {
    if (seconds < 60)
        return "Under a minute";
    int minutes = (int)(seconds / 60 + 0.5);
    if (minutes < 60)
        return format("%d min", minutes);
    return format("%d h %d min", minutes / 60, minutes % 60);
}

/// Where the next character of some UTF-8 starts.
size_t nextCharacter(const std::string& text, size_t position) {
    position++;
    while (position < text.size() && ((u8)text[position] & 0xC0) == 0x80)
        position++;
    return position;
}

/// What goes on a tile when a game has no icon to show: the first letter of its first two words.
std::string initialsOf(const std::string& name) {
    std::string initials;
    bool atStart = true;
    for (size_t i = 0; i < name.size() && initials.size() < 8;) {
        size_t next = nextCharacter(name, i);
        char c = name[i];
        if (c == ' ') {
            atStart = true;
        } else if (atStart) {
            initials += name.substr(i, next - i);
            atStart = false;
            if (initials.size() >= 2 && (u8)initials[0] < 0x80)
                break;
            if ((u8)initials[0] >= 0x80)
                break;
        }
        i = next;
    }
    return initials;
}

}  // namespace
// -------------------------------------------------------------------------------------------------------------------
// Pieces

/// Words that explain something, wrapped over as many lines as there's room for. Anything that still doesn't fit ends in an ellipsis rather
/// than stopping mid-sentence, and is noted, so the tests can say so.
float App::drawExplanation(Canvas& c, float x, float baseline, const std::string& text, float size, float width, float lineHeight, Color color, int maxLines) {
    auto lines = wrapText(_font, text, size, width);
    if (maxLines > 0 && (int)lines.size() > maxLines) {
        _cut.push_back(text);
        lines.resize((size_t)maxLines);
        std::string last = lines.back() + "\xE2\x80\xA6";
        if (_font.measure(last, size) > width)
            last = fitText(_font, last, size, width);
        lines.back() = last;
    }
    for (auto& line : lines) {
        c.text(_font, x, baseline, line, size, color);
        baseline += lineHeight;
    }
    return baseline;
}

/// As many lines as the longest description takes, up to four, so none is cut short and the list above doesn't move from one to the next.
int App::descriptionLines(const std::vector<OptionItem>& items, float width) {
    size_t most = 2;
    for (auto& item : items)
        most = std::max(most, wrapText(_font, item.help, 15, width).size());
    return (int)std::min<size_t>(most, 4);
}

void App::draw(Canvas& c) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    c.clearClip();
    _cut.clear();
    _lettersForIcons.clear();
    if (drawOverMenuBehind(c))
        return;
    c.clear(t.background);
    _hits.clear();
    switch (_screen) {
        case Screen::Main:
            drawMain(c);
            break;
        case Screen::Job:
            drawJob(c);
            break;
        case Screen::Results:
            drawResults(c);
            break;
        case Screen::NoKeys:
            drawNoKeys(c);
            break;
        case Screen::Browse:
            drawBrowse(c);
            break;
        case Screen::Welcome:
            drawWelcome(c);
            break;
        case Screen::Settings:
            drawSettings(c);
            break;
    }
    if (!_toast.empty())
        drawToast(c);
    if (_menu) {
        drawMenuBehind(c);
        _menuBehind.resize((size_t)c.width() * c.height());
        for (int y = 0; y < c.height(); y++)
            memcpy(_menuBehind.data() + (size_t)y * c.width(), c.row(y), (size_t)c.width() * sizeof(u32));
        _menuBehindPage = _menu->page;
        _menuBehindItems = (int)_menu->items.size();
        _menuBehindStatus.clear();
        drawMenu(c);
    } else if (!_menuBehind.empty()) {
        std::vector<u32>().swap(_menuBehind);
    }
    if (_dialog)
        drawDialog(c);
}

/// With the + menu open, everything behind it stays as it was until it closes, but for the line at the bottom saying what's going on.
/// False if there's nothing kept from before to draw it over.
bool App::drawOverMenuBehind(Canvas& c) {
    if (!_menu || _menuBehindPage != _menu->page || _menuBehindItems != (int)_menu->items.size() || _menuBehind.empty())
        return false;
    const Theme& t = _dark ? DarkTheme : LightTheme;
    auto restore = [&] {
        for (int y = 0; y < c.height(); y++)
            memcpy(c.row(y), _menuBehind.data() + (size_t)y * c.width(), (size_t)c.width() * sizeof(u32));
    };
    if (_screen == Screen::Main) {
        sys::Lock lock(_mutex);
        std::string status = format("%d %d %d %d %d %d %d ", (int)_jobKind.load(), _analystRunning ? 1 : 0, _analystMeasuring ? 1 : 0, _analysisIndex, _jobIndex, _jobCount,
                                    _scanningTab.load()) + _analysisTitle;
        if (status != _menuBehindStatus) {
            _menuBehindStatus = status;
            Rect strip{0, FooterY, ScreenW, ScreenH - FooterY};
            restore();
            c.setClip(strip);
            c.fill(strip, t.background);
            if (_overview)
                drawOverviewFooter(c);
            else
                drawFooter(c, visibleRowsLocked(_tab));
            c.fill(strip, t.scrim.withAlpha(150));
            c.clearClip();
            for (int y = FooterY; y < c.height(); y++)
                memcpy(_menuBehind.data() + (size_t)y * c.width(), c.row(y), (size_t)c.width() * sizeof(u32));
        }
    }
    restore();
    drawMenu(c);
    if (_dialog)
        drawDialog(c);
    return true;
}

void App::drawToast(Canvas& c) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    constexpr float Size = 17;
    constexpr int PadX = 22, Height = 42;
    int width = (int)_font.measure(_toast, Size) + PadX * 2;
    Rect pill{(ScreenW - width) / 2, FooterY - Height - 12, width, Height};
    c.shadow(pill, 14, 14, Color{0, 0, 0, 70});
    c.fillRound(pill, Height / 2, t.raised);
    c.textCenter(_font, ScreenW / 2.0f, pill.y + 27.0f, _toast, Size, t.text);
}

void App::drawButtonGlyph(Canvas& c, float cx, float cy, const char* name, float radius, Color fill, Color ink) {
    size_t length = strlen(name);
    if (!strcmp(name, "L") || !strcmp(name, "R") || !strcmp(name, "ZL") || !strcmp(name, "ZR")) {
        int w = length == 1 ? 26 : 32;
        c.fillRound(Rect{(int)cx - w / 2, (int)cy - 10, w, 20}, 6, fill);
        c.textCenter(_font, cx, cy + 5, name, 13.5f, ink, true);
        return;
    }
    c.fillCircle(cx, cy, radius, fill);
    float arm = radius * 0.5f;
    if (length == 2 && name[1] == 'S') {
        c.textCenter(_font, cx, cy + radius * 0.34f, name, radius * 0.84f, ink, true);
    } else if (!strcmp(name, "+")) {
        c.line(cx - arm, cy, cx + arm, cy, 2.2f, ink);
        c.line(cx, cy - arm, cx, cy + arm, 2.2f, ink);
    } else if (!strcmp(name, "-")) {
        c.line(cx - arm, cy, cx + arm, cy, 2.2f, ink);
    } else if (!strcmp(name, "<>")) {
        float w = radius * 0.3f;
        c.line(cx - w, cy - arm * 0.9f, cx - w - arm * 0.8f, cy, 2.0f, ink);
        c.line(cx - w - arm * 0.8f, cy, cx - w, cy + arm * 0.9f, 2.0f, ink);
        c.line(cx + w, cy - arm * 0.9f, cx + w + arm * 0.8f, cy, 2.0f, ink);
        c.line(cx + w + arm * 0.8f, cy, cx + w, cy + arm * 0.9f, 2.0f, ink);
    } else {
        c.textCenter(_font, cx, cy + radius * 0.42f, name, radius * 1.16f, ink, true);
    }
}

void App::drawHints(Canvas& c, const std::vector<Hint>& hints) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    constexpr float Radius = 13;
    constexpr float LabelSize = 16;
    constexpr float Gap = 18;
    float x = ScreenW - 24;
    for (auto it = hints.rbegin(); it != hints.rend(); ++it) {
        float labelW = _font.measure(it->label, LabelSize);
        float start = x - labelW - 8 - Radius * 2;
        Color ink = it->enabled ? t.text : t.faint;
        drawButtonGlyph(c, start + Radius, (float)HintY, it->button, Radius, ink, t.background);
        c.text(_font, start + Radius * 2 + 8, HintY + LabelSize * 0.36f, it->label, LabelSize, ink);
        if (it->enabled)
            _hits.push_back(Hit{Rect{(int)start - 8, FooterY + 4, (int)(x - start) + 16, ScreenH - FooterY - 4}, it->action});
        x = start - Gap;
    }
}

void App::drawTick(Canvas& c, float cx, float cy, float radius, bool ticked, bool enabled) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    if (ticked) {
        c.fillCircle(cx, cy, radius, t.accent);
        float s = radius / 13;
        c.line(cx - 6 * s, cy + 0.5f * s, cx - 1.5f * s, cy + 5 * s, 2.6f * s, t.onAccent);
        c.line(cx - 1.5f * s, cy + 5 * s, cx + 6.5f * s, cy - 4.5f * s, 2.6f * s, t.onAccent);
    } else {
        int r = (int)radius;
        c.strokeRound(Rect{(int)cx - r, (int)cy - r, r * 2, r * 2}, r, 2, enabled ? t.faint : t.line);
    }
}

void App::drawTile(Canvas& c, const std::shared_ptr<Image>& icon, Color tile, const std::string& name, int x, int y, int size, int radius) {
    if (icon && icon->w == size && icon->h == size) {
        c.image(*icon, x, y, radius);
        return;
    }
    if (icon && !icon->empty())
        _lettersForIcons.push_back(name);
    c.fillRound(Rect{x, y, size, size}, radius, tile);
    float textSize = size * 0.38f;
    c.textCenter(_font, x + size / 2.0f, y + size / 2.0f + textSize * 0.36f, initialsOf(name), textSize, Color{255, 255, 255}, true);
}

void App::drawSpinner(Canvas& c, float cx, float cy, float radius) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    constexpr int Dots = 8;
    int head = (int)(_time * 10) % Dots;
    for (int i = 0; i < Dots; i++) {
        double angle = i * 2 * 3.14159265 / Dots;
        int behind = (head - i + Dots) % Dots;
        c.fillCircle(cx + (float)cos(angle) * radius, cy + (float)sin(angle) * radius, radius * 0.24f, t.accent.withAlpha(255 - behind * 30));
    }
}

void App::drawBar(Canvas& c, Rect r, double fraction, Color fill) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    c.fillRound(r, r.h / 2, t.raised);
    fraction = std::max(0.0, std::min(1.0, fraction));
    if (fraction > 0) {
        Rect part = r;
        part.w = std::max(r.h, (int)(r.w * fraction + 0.5));
        c.fillRound(part, r.h / 2, fill);
    }
}

// -------------------------------------------------------------------------------------------------------------------
// The list

void App::drawStorage(Canvas& c, int x, int width, const char* label, i64 free, i64 total, i64 frees) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    if (free < 0 || total <= 0)
        return;
    c.text(_font, (float)x, 30, label, 14, t.dim);
    c.textRight(_font, (float)(x + width), 30, formatSize(free) + " free", 14, t.text);
    drawMeterBar(c, Rect{x, 40, width, 5}, free, total, frees);
}

/// The same on every screen: grey for what's taken, turning amber when it's nearly full, and at its end, in the accent colour, the part
/// that compressing what's ticked would free.
void App::drawMeterBar(Canvas& c, Rect bar, i64 free, i64 total, i64 frees) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    int radius = bar.h / 2;
    c.fillRound(bar, radius, t.raised);
    double used = std::max(0.0, std::min(1.0, 1.0 - (double)free / (double)total));
    double freed = std::max(0.0, std::min(used, (double)frees / (double)total));
    int usedW = (int)lround(bar.w * used);
    int keptW = (int)lround(bar.w * (used - freed));
    if (usedW <= 0)
        return;
    usedW = std::max(usedW, bar.h);
    Color taken = used > 0.92 ? t.warn : t.used;
    if (keptW >= usedW) {
        c.fillRound(Rect{bar.x, bar.y, usedW, bar.h}, radius, taken);
        return;
    }
    c.fillRound(Rect{bar.x, bar.y, usedW, bar.h}, radius, t.accent);
    if (keptW <= 0)
        return;
    // Where what's kept meets what's freed is a straight edge, with a hairline between them.
    if (keptW > radius * 2) {
        c.fillRound(Rect{bar.x, bar.y, keptW, bar.h}, radius, taken);
        c.fill(Rect{bar.x + keptW - radius, bar.y, radius, bar.h}, taken);
    } else {
        c.fill(Rect{bar.x + radius, bar.y, std::max(keptW - radius, 0), bar.h}, taken);
    }
    c.fill(Rect{bar.x + keptW, bar.y, 2, bar.h}, t.background);
}

void App::drawTopBar(Canvas& c) {
    const Theme& t = _dark ? DarkTheme : LightTheme;

    constexpr float TabSize = 19;
    constexpr float TabGap = 30;
    constexpr int Positions = TabCount + 1;
    const char* names[Positions] = {"Overview", "Installed games", "Game files"};
    float xs[Positions], widths[Positions];
    float x = Margin + 42;
    int here = position();
    for (int i = 0; i < Positions; i++) {
        widths[i] = _font.measure(names[i], TabSize, i == here);
        xs[i] = x;
        x += widths[i] + TabGap;
    }
    drawButtonGlyph(c, xs[0] - 28, 37, "L", 0, t.raised, t.dim);
    drawButtonGlyph(c, x - TabGap + 28, 37, "R", 0, t.raised, t.dim);
    for (int i = 0; i < Positions; i++) {
        c.text(_font, xs[i], 44, names[i], TabSize, here == i ? t.text : t.dim, here == i);
        _hits.push_back(Hit{Rect{(int)xs[i] - 8, 0, (int)widths[i] + 16, TopBarH}, [this, i] { goToPosition(i); }});
    }
    int from = std::min((int)_tabShown, Positions - 1), to = std::min(from + 1, Positions - 1);
    float part = (float)_tabShown - from;
    c.fillRound(Rect{(int)(xs[from] + (xs[to] - xs[from]) * part), 56, (int)(widths[from] + (widths[to] - widths[from]) * part), 3}, 1, t.accent);

    // The overview shows these large, with what can be freed, so they'd only say it twice there.
    if (_overview)
        return;
    i64 sd = freedOnLocked(Storage::Sd), console = freedOnLocked(Storage::Nand);
    if (_freeUsb >= 0) {
        drawStorage(c, 770, 140, "SD card", _freeSd, _totalSd, sd);
        drawStorage(c, 930, 140, "Console", _freeNand, _totalNand, console);
        drawStorage(c, 1090, 140, "USB", _freeUsb, _totalUsb, 0);
    } else {
        drawStorage(c, 830, 190, "SD card", _freeSd, _totalSd, sd);
        drawStorage(c, 1050, 190, "Console", _freeNand, _totalNand, console);
    }
}

void App::drawColumns(Canvas& c, const std::vector<Row*>& rows) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    constexpr float Size = 14;
    constexpr float Middle = TopBarH + ColumnsH / 2.0f;
    constexpr float Baseline = Middle + 5;

    int ticked = 0, tickable = 0;
    for (auto* row : rows) {
        if (row->blocked.empty()) {
            tickable++;
            ticked += row->ticked ? 1 : 0;
        }
    }
    if (tickable > 0) {
        bool all = ticked == tickable;
        drawTick(c, TickX, Middle, 9, all, true);
        if (!all && ticked > 0)
            c.line(TickX - 4.0f, Middle, TickX + 4.0f, Middle, 2.2f, t.accent);
        _hits.push_back(Hit{Rect{TickX - 22, TopBarH, 44, ColumnsH}, [this, all] { tickAll(!all); }});
    }

    c.fill(Rect{0, ListTop - 1, ScreenW, 1}, t.line);

    // The views of the list, with how many games each has, as one control over the game column: the one shown is filled in, unlike the
    // lists' names above, which are underlined, so the two don't read as the same thing. Left and right on the D-pad, which go through
    // them, are shown after it, as R is after the lists. Each can be tapped too.
    constexpr float ViewSize = 16;
    constexpr int PillH = 36, Inset = 4, Pad = 18;
    auto views = viewsOffered();
    std::vector<std::string> labels;
    std::vector<int> widths;
    int total = Inset * 2;
    for (View view : views) {
        int count = 0;
        for (auto& row : _rows)
            count += row.tab == _tab && inViewLocked(row, view) ? 1 : 0;
        labels.push_back(format("%s %d", viewName(view), count));
        widths.push_back((int)_font.measure(labels.back(), ViewSize, true) + Pad * 2);
        total += widths.back();
    }
    Rect pill{IconX, (int)(Middle - PillH / 2.0f), total, PillH};
    c.fillRound(pill, PillH / 2, t.segmentBack);
    c.strokeRound(pill, PillH / 2, 1, t.line);
    int x = pill.x + Inset;
    for (size_t i = 0; i < views.size(); i++) {
        bool shown = views[i] == _view[_tab];
        Rect segment{x, pill.y + Inset, widths[i], PillH - Inset * 2};
        if (shown)
            c.fillRound(segment, segment.h / 2, t.segmentOn);
        c.textCenter(_font, x + widths[i] / 2.0f, Middle + 6, labels[i], ViewSize, shown ? t.text : t.dim, shown);
        View view = views[i];
        _hits.push_back(Hit{Rect{x, TopBarH, widths[i], ColumnsH}, [this, view] { setView(view); }});
        x += widths[i];
    }
    constexpr float Radius = 12;
    drawButtonGlyph(c, pill.right() + 10 + Radius, Middle, "<>", Radius, t.raised, t.dim);

    // The column it's sorted by says so itself, in the accent colour with an arrow, rather than a line of words that reads like one more
    // column. By name needs no saying.
    if (rows.empty())
        return;
    auto column = [&](float right, const char* label, bool sorted) {
        if (!sorted) {
            c.textRight(_font, right, Baseline, label, Size, t.dim);
            return;
        }
        c.textRight(_font, right - 14, Baseline, label, Size, t.accent, true);
        c.line(right - 10, Middle - 2, right - 5.5f, Middle + 3, 2, t.accent);
        c.line(right - 5.5f, Middle + 3, right - 1, Middle - 2, 2, t.accent);
    };
    // Where what's saved is an estimate, it's what each is sure to save, and the column says so.
    bool atLeast = std::any_of(rows.begin(), rows.end(), [](const Row* r) { return r->hasEstimate && r->state != RowState::Done && r->estimate.atLeast(); });
    column(NowRight, "Now", _settings.sort == 1);
    column(AfterRight, "After", false);
    column(SavedRight, atLeast ? "Saves at least" : "Saved", _settings.sort == 0);
}

App::ShownRow App::shownLocked(const Row& row) const {
    ShownRow shown;
    bool blocked = !row.blocked.empty();
    bool compressed = isCompressed(row);
    bool toInstall = compressedToInstallLocked(row);

    // With two files of the same game on a list, which file it is matters whatever else there is to say.
    std::string whichFile;
    if (row.tab != TabInstalled && row.extracted.empty()) {
        size_t separator = row.detail.rfind("\xC2\xB7");
        if (separator != std::string::npos)
            whichFile = "  \xC2\xB7" + row.detail.substr(separator + 2);
    }

    shown.second = row.detail;
    shown.secondKind = ShownRow::Plain;
    if (blocked) {
        shown.second = row.blocked;
        shown.secondKind = ShownRow::Faint;
    } else if (row.state == RowState::Failed) {
        // In a few plain words, which the failure as it's said, under About this game, doesn't always manage.
        shown.second = plainReason(row.message);
        shown.secondKind = ShownRow::Bad;
    } else if (row.state == RowState::Done) {
        shown.second = row.freed > 0 ? format("%s. %s freed", _settings.compress ? "Compressed" : "Repacked", formatSize(row.freed).c_str()) : "Done" + whichFile;
        shown.secondKind = ShownRow::Good;
    } else if (row.updateOverCopy) {
        shown.second = UpdateToMakePart;
        shown.secondKind = ShownRow::Warn;
    } else if (toInstall) {
        shown.second = "Compressed, not installed yet" + whichFile;
        shown.secondKind = ShownRow::Good;
    } else if (compressed) {
        // What compressing freed, which a copy this tool made says, or that its makers compressed it. Installed, a game that says neither
        // had nothing compressed: it's as small as it gets, as a game with all its data in its program is. A game file a version before 1.5
        // made doesn't say what it came to before, and is only known to be compressed.
        i64 freed = row.hasEstimate ? row.estimate.freedBytes : 0;
        bool installed = row.tab == TabInstalled;
        shown.second = row.hasEstimate && row.estimate.byMakers ? "Compressed by its developer" + whichFile
                     : freed > 0 ? format(installed ? "Compressed, %s freed" : "Compressed, %s smaller", formatSize(freed).c_str()) + whichFile
                     : installed ? "Nothing to gain: no game data to compress" : "Already compressed" + whichFile;
        shown.secondKind = ShownRow::Good;
    } else if (row.hasEstimate && row.estimate.olderCopy && isDoneLocked(row)) {
        // Done as it was, until compressing it again is sure to be worth it: what it freed, and the columns what making it again would save.
        shown.second = row.estimate.freedBytes > 0 ? format("Compressed by an older version, %s freed", formatSize(row.estimate.freedBytes).c_str()) : "Compressed by an older version";
        shown.secondKind = ShownRow::Good;
    } else if (row.hasEstimate && row.estimate.byMakers && row.belowMinimum.empty() && !row.notSure && _settings.compress) {
        // Its developer compressed it, and making it again here is worth it, which the columns say: to do, but only ever ticked by hand, as
        // its updates then need its original. Not worth it, or not sure yet, it says so as any other game does, below.
        shown.second = whichFile.empty() ? std::string("Compressed by its developer: updating it then needs its original") : "Compressed by its developer" + whichFile;
        shown.secondKind = ShownRow::Warn;
    } else if (!row.belowMinimum.empty()) {
        shown.second = whichFile.empty() ? row.belowMinimum : row.belowMinimum.substr(0, row.belowMinimum.find(':')) + whichFile;
        shown.secondKind = ShownRow::Warn;
    } else if (row.notSure) {
        // It may save more than a first look can say. Thorough, it's read in full by itself in turn. Quick, it stays as it is unless it's ticked.
        shown.second = std::string(_settings.thorough ? "May save more: it's measured in turn" : "May save more: Thorough analysis measures it") + whichFile;
    } else if (row.hasEstimate && row.estimate.olderCopy) {
        // Made by a version from before repeats were stored once: what it freed then, and the columns say what making it again saves.
        shown.second = row.estimate.freedBytes > 0 ? format("Compressed by an older version, %s freed", formatSize(row.estimate.freedBytes).c_str()) : "Compressed by an older version";
    } else if (row.hasEstimate && row.estimate.packedBytes > 0 && row.estimate.inputBytes != row.estimate.packedBytes) {
        // Being installed, an NSZ is compared with what it takes installed as it is, which its Now says, so this says what the file is.
        shown.second = format("A %s file, %s installed as it is", formatSize(row.estimate.packedBytes).c_str(), formatSize(row.estimate.inputBytes).c_str()) + whichFile;
    }

    // A packed file being installed is as big as what it takes installed as it is, which is what it's compared with.
    shown.now = formatSize(row.hasEstimate && row.estimate.packedBytes > 0 ? row.estimate.inputBytes : row.now);
    if (row.state == RowState::Working) {
        // Read in full, it takes a while, so it says that's what's going on.
        // A game being read in full is still "Measuring" while it waits for first looks in the middle of it.
        shown.status = row.hasEstimate && (!row.estimate.measured || row.measureAgain) && (_analystMeasuring || _lookingWhileMeasuring) ? "Measuring" : "Looking at it";
    } else if (toInstall) {
        // Nothing to save, as it's compressed already: what's left is putting it on the console.
        shown.status = "Ready to install";
        shown.after = shown.now;
        shown.saved = "Nothing more";
        shown.nothing = true;
    } else if (compressed) {
        // "Nothing" alone, beside what it freed and under a heading of Saved, would read as if compressing it had saved nothing.
        shown.status = "(tick)";
        shown.after = shown.now;
        shown.saved = "Nothing more";
        shown.nothing = true;
    } else if (row.notSure) {
        // A first look can't vouch for it, so there's no figure to give until it's measured.
        shown.saved = "Not sure";
        shown.notSure = true;
    } else if (row.hasEstimate) {
        // What it's sure to save, and what it comes to with that, so the two add up. One that would come out larger says by how much, below
        // zero and in red, when that's a fact about it (sureToGrow).
        bool grows = row.estimate.sureToGrow(_settings.compress) && !row.estimate.olderCopy && !row.estimate.byMakers;
        // Sure to gain under half a percent, as the figure shown would say, is nothing to gain, as its line says: a figure of a few kilobytes
        // is only the margin of error.
        bool tiny = _settings.compress && row.estimate.sureSavedFraction() < NothingToGain;
        if ((row.estimate.sureSavedBytes() > 0 && !tiny) || grows) {
            shown.after = formatSize(row.estimate.mostBytes());
            shown.saved = formatSize(row.estimate.sureSavedBytes());
            // Under 1%, to a tenth, as a whole number would say 0% beside what it saves.
            double fraction = row.estimate.sureSavedFraction();
            shown.share = fraction > -0.01 && fraction < 0.01 ? format("%.1f%%", fraction * 100) : format("%.0f%%", fraction * 100);
        } else if (_settings.compress && !row.estimate.measured) {
            // A first look can't say a game saves nothing, as for one its developer compressed, made again here: it may save more, which
            // reading it in full finds out.
            shown.saved = "Not sure";
            shown.notSure = true;
        } else {
            // Measured, or nothing to compress: it saves nothing, or only the margin of error, at the size it is. 0 B or a figure below zero
            // misled, and no figure at all looked like one still to come.
            shown.after = shown.now;
            shown.saved = "Nothing";
            shown.nothing = true;
        }
    } else if (!blocked && row.state != RowState::Failed) {
        // Not looked at yet, so nothing is known about it.
        shown.after = shown.saved = "\xE2\x80\x93";
    }
    return shown;
}

void App::drawRow(Canvas& c, const Row& row, int y) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    bool blocked = !row.blocked.empty();

    drawTick(c, TickX, y + RowH / 2.0f, 13, row.ticked && !blocked, !blocked);
    drawTile(c, row.icon, row.tile, row.name, IconX, y + (RowH - IconSize) / 2, IconSize, 10);

    ShownRow shown = shownLocked(row);
    bool compressed = isCompressed(row);
    Color main = blocked ? t.faint : row.ticked || compressed ? t.text : t.dim;
    // Everything in a row is placed from its middle, so it stays in the middle whatever height rows are.
    float mid = y + RowH / 2.0f;
    c.textFit(_font, TextX, mid - 5, row.name, 20, TextW, main);

    const Color kinds[] = {t.dim, t.faint, t.bad, t.accent, t.warn};
    c.textFit(_font, TextX, mid + 18, shown.second, 14.5f, TextW, kinds[shown.secondKind]);

    float number = mid + 6;
    c.textRight(_font, NowRight, number, shown.now, 16.5f, main);

    if (row.state == RowState::Working) {
        drawSpinner(c, AfterRight - 8.0f, y + RowH / 2.0f, 9);
        c.text(_font, AfterRight + 16.0f, number - 1, shown.status, 15, t.dim);
    } else if (shown.status == "Ready to install") {
        c.textRight(_font, BarRight, number, shown.status, 16.5f, row.ticked ? t.accent : t.dim, row.ticked);
    } else if (compressed) {
        drawTick(c, BarRight - 13.0f, y + RowH / 2.0f, 13, true, true);
    } else if (shown.notSure) {
        c.textRight(_font, SavedRight, number, shown.saved, 16.5f, row.ticked ? t.text : t.dim);
    } else if (row.hasEstimate && !shown.nothing) {
        bool wanted = row.belowMinimum.empty();
        bool grows = row.estimate.savedBytes() < 0;
        Color strong = grows ? t.bad : !row.ticked ? t.dim : wanted ? t.accent : t.warn;
        c.textRight(_font, AfterRight, number, shown.after, 16.5f, main);
        c.textRight(_font, SavedRight, number, shown.saved, 16.5f, strong, true);
        c.textRight(_font, BarRight, mid - 4, shown.share, 16.5f, strong, true);
        drawBar(c, Rect{BarX, (int)(mid + 6), BarRight - BarX, 6}, row.estimate.sureSavedFraction(), strong);
    } else if (!shown.after.empty() && !shown.nothing) {
        c.textRight(_font, AfterRight, number, shown.after, 16.5f, t.faint);
        c.textRight(_font, SavedRight, number, shown.saved, 16.5f, t.faint);
    }
    // Sure to save nothing, compressed already or not: the size it stays at, and that in words, beside its tick or what's left to do.
    if (shown.nothing) {
        c.textRight(_font, AfterRight, number, shown.after, 16.5f, main);
        c.textRight(_font, SavedRight, number, shown.saved, 16.5f, blocked ? t.faint : t.dim);
    }
}

void App::drawEmpty(Canvas& c, const std::string& title, const std::string& detail, bool spinner) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    constexpr float Center = ScreenW / 2.0f;
    float y = ListTop + ListH / 2.0f - 30;
    if (spinner) {
        drawSpinner(c, Center, y - 44, 15);
    }
    c.textCenter(_font, Center, y, title, 23, t.text, true);
    if (!detail.empty()) {
        auto lines = wrapText(_font, detail, 17, 800);
        float baseline = y + 34;
        for (auto& line : lines) {
            c.textCenter(_font, Center, baseline, line, 17, t.dim);
            baseline += 25;
        }
    }
}

void App::drawMain(Canvas& c) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    sys::Lock lock(_mutex);
    drawTopBar(c);
    if (_overview) {
        drawOverview(c);
        drawOverviewFooter(c);
        return;
    }
    auto rows = visibleRowsLocked(_tab);
    drawColumns(c, rows);

    int count = (int)rows.size();
    if (count == 0) {
        drawEmptyList(c);
    } else {
        c.setClip(Rect{0, ListTop, ScreenW, ListH});
        int focusY = ListTop + (int)lround(_focusShown * RowH - _scrollShown);
        Rect focus{20, focusY + 3, ScreenW - 44, RowH - 6};
        c.fillRound(focus, 12, t.focus);
        c.strokeRound(focus, 12, 2, t.accent);

        int first = std::max(0, (int)(_scrollShown / RowH));
        int last = std::min(count - 1, (int)((_scrollShown + ListH) / RowH));
        for (int i = first; i <= last; i++) {
            int y = ListTop + i * RowH - (int)lround(_scrollShown);
            drawRow(c, *rows[(size_t)i], y);
            int top = std::max(y, ListTop), bottom = std::min(y + RowH, ListTop + ListH);
            if (bottom > top) {
                _hits.push_back(Hit{Rect{0, top, ScreenW, bottom - top}, [this, i] {
                    _focus[_tab] = i;
                    toggleRow(i);
                }});
            }
        }
        c.clearClip();

        if (count > VisibleRows) {
            double most = (double)count * RowH - ListH;
            int thumb = std::max(40, ListH * VisibleRows / count);
            int thumbY = ListTop + (int)((ListH - thumb) * (_scrollShown / most));
            c.fillRound(Rect{ScreenW - 14, thumbY, 4, thumb}, 2, t.faint);
        }
    }

    drawFooter(c, rows);
}

//// An icon made smaller once, which keeps it crisp, rather than each time it's drawn.
std::shared_ptr<Image> App::smallIcon(const std::shared_ptr<Image>& icon, int size) {
    if (!icon || icon->empty() || (icon->w == size && icon->h == size))
        return icon;
    auto found = _smallIcons.find({icon.get(), size});
    if (found != _smallIcons.end() && found->second.first.lock() == icon)
        return found->second.second;
    if (_smallIcons.size() > 128)
        _smallIcons.clear();
    auto small = std::make_shared<Image>(icon->scaledTo(size, size));
    _smallIcons[{icon.get(), size}] = {icon, small};
    return small;
}

/// The one number that matters and, beside each place games go, how full it is and how much of that compressing what's ticked would free.
/// Below that, a card for each list with what there is to do on it, the buttons that do it, the games that save the most, and what's done.
// Where the overview's parts go: the bars of free space, then a card for each list, with what's ticked, its buttons, the games under them,
// and the lines at its bottom.
constexpr int OverviewMeterTop = TopBarH + 85, OverviewMeterGap = 40, OverviewMeterH = 12;
constexpr int OverviewCardW = 590, OverviewCardGap = 20, OverviewBottom = FooterY - 14;
constexpr int CardPad = 24, CardInset = 12, MainLineH = 70, SecondLineH = 42, GameRowH = 44;
constexpr int ButtonH = 48, ActW = 300, ButtonGap = 16, OtherW = 226;
/// How far below the middle of a card the button goes that a reason has above it.
constexpr int ButtonBelowMiddle = 30;

/// Where each card goes, and every place on it the pointer stops. A card with something ticked has its button that does it and the one
/// that opens the list to choose, under what's ticked, then the games under them there's room for, then the lines at its bottom, which each
/// card has in the same place.
App::OverviewLayout App::overviewLayout(const Overview& overview) const {
    OverviewLayout layout;
    int meters = (int)overview.meters.size();
    int top = meters == 0 ? TopBarH + 88 : OverviewMeterTop + (meters - 1) * OverviewMeterGap + OverviewMeterH + 27;
    auto add = [&](OverviewStop::Kind kind, int tab, int line, int game, const std::string& key, Rect rect) {
        OverviewStop stop;
        stop.kind = kind;
        stop.tab = tab;
        stop.line = line;
        stop.game = game;
        stop.key = key;
        stop.rect = rect;
        layout.stops.push_back(stop);
    };
    for (int tab = 0; tab < TabCount; tab++) {
        const OverviewCard& card = overview.cards[tab];
        Rect area{40 + tab * (OverviewCardW + OverviewCardGap), top, OverviewCardW, OverviewBottom - top};
        bool hasMain = !card.lines.empty() && OverviewLine::atTop(card.lines[0].kind);
        int seconds = (int)card.lines.size() - (hasMain ? 1 : 0);
        int secondTop = area.bottom() - 12 - seconds * SecondLineH;
        Rect body{area.x + CardInset, area.y + 50, area.w - CardInset * 2, (seconds > 0 ? secondTop - 6 : area.bottom() - 16) - (area.y + 50)};
        layout.cards[tab] = area;
        layout.bodies[tab] = body;
        layout.secondTop[tab] = secondTop;
        layout.summaries[tab] = Rect{};
        int primary = primaryLine(card);
        int left = area.x + CardPad, width = area.w - CardPad * 2;
        if (hasMain && card.lines[0].kind == OverviewLine::ToDo) {
            int summary = MainLineH;
            layout.summaries[tab] = Rect{body.x, body.y, body.w, summary};
            int y = body.y + summary + 4;
            if (primary >= 0) {
                add(OverviewStop::Act, tab, primary, -1, "", Rect{left, y, ActW, ButtonH});
                add(OverviewStop::Choose, tab, 0, -1, "", Rect{left + ActW + ButtonGap, y, width - ActW - ButtonGap, ButtonH});
            } else {
                add(OverviewStop::Choose, tab, 0, -1, "", Rect{left, y, ActW, ButtonH});
            }
            y += ButtonH + 8;
            for (size_t i = 0; i < card.biggest.size() && y + GameRowH <= body.bottom(); i++, y += GameRowH)
                add(OverviewStop::Game, tab, 0, (int)i, card.biggest[i].key, Rect{body.x, y, body.w, GameRowH});
        } else if (hasMain && card.lines[0].sources) {
            // No game files at all: the reason, and under it the button that says where they're looked for.
            add(OverviewStop::Sources, tab, 0, -1, "", Rect{area.x + (area.w - OtherW) / 2, body.y + body.h / 2 + ButtonBelowMiddle, OtherW, ButtonH});
        } else if (hasMain) {
            // Nothing to count: the reason fills the card.
            add(OverviewStop::Line, tab, 0, -1, "", body);
        } else if (primary >= 0) {
            // Everything here is done, but what's compressed can still be installed, which is what the button does.
            add(OverviewStop::Act, tab, primary, -1, "", Rect{area.x + (area.w - ActW) / 2, body.y + body.h / 2 + ButtonBelowMiddle, ActW, ButtonH});
        }
        for (int i = 0; i < seconds; i++)
            add(OverviewStop::Line, tab, (hasMain ? 1 : 0) + i, -1, "", Rect{body.x, secondTop + i * SecondLineH, body.w, SecondLineH});
    }
    return layout;
}

/// What the pointer was on, if it's still there: the same button on the same card, the same game, or the same line. Otherwise the button
/// that does what the card is there for, or whatever else is on the card, or the other card's button.
int App::overviewStopIndex(const Overview& overview, const OverviewLayout& layout) const {
    int sameKind = -1, sameLine = -1, act = -1, sameCard = -1, anyAct = -1;
    for (int i = 0; i < (int)layout.stops.size(); i++) {
        const OverviewStop& stop = layout.stops[(size_t)i];
        if (stop.kind == OverviewStop::Act && anyAct < 0)
            anyAct = i;
        if (stop.tab != _overviewAt.tab)
            continue;
        if (stop.kind == OverviewStop::Game && !_overviewAt.game.empty() && stop.key == _overviewAt.game)
            return i;
        if (sameCard < 0)
            sameCard = i;
        if (stop.kind == OverviewStop::Act && act < 0)
            act = i;
        bool button = stop.kind == OverviewStop::Act || stop.kind == OverviewStop::Choose || stop.kind == OverviewStop::Sources;
        if (button && stop.kind == _overviewAt.stop && sameKind < 0)
            sameKind = i;
        if (stop.kind == OverviewStop::Line && _overviewAt.stop == OverviewStop::Line && sameLine < 0) {
            OverviewLine::Kind kind = overview.cards[stop.tab].lines[(size_t)stop.line].kind;
            if (kind == _overviewAt.kind || (OverviewLine::atTop(kind) && OverviewLine::atTop(_overviewAt.kind)))
                sameLine = i;
        }
    }
    if (sameKind >= 0)
        return sameKind;
    if (sameLine >= 0)
        return sameLine;
    if (act >= 0)
        return act;
    if (sameCard >= 0)
        return sameCard;
    return anyAct >= 0 ? anyAct : 0;
}

/// Up and down go to what's nearest on the same card that way, keeping to the same column where there's one there. Left and right go to
/// what's beside it on the same row, or else straight across to the other card, to what's nearest in height, and of those the one nearest
/// the side it comes in from.
int App::nextOverviewStop(const OverviewLayout& layout, int from, int move, int across) {
    const OverviewStop& at = layout.stops[(size_t)from];
    auto midY = [](const Rect& r) { return r.y + r.h / 2; };
    auto midX = [](const Rect& r) { return r.x + r.w / 2; };
    int best = -1;
    long long bestScore = 0;
    auto consider = [&](int i, long long score) {
        if (best < 0 || score < bestScore) {
            best = i;
            bestScore = score;
        }
    };
    if (move != 0) {
        for (int i = 0; i < (int)layout.stops.size(); i++) {
            const OverviewStop& stop = layout.stops[(size_t)i];
            int ahead = (midY(stop.rect) - midY(at.rect)) * move;
            if (i == from || stop.tab != at.tab || ahead <= 0)
                continue;
            bool sameColumn = stop.rect.x < at.rect.right() && at.rect.x < stop.rect.right();
            consider(i, (long long)ahead * 4 + (sameColumn ? 0 : abs(midX(stop.rect) - midX(at.rect))));
        }
        return best >= 0 ? best : from;
    }
    if (across == 0)
        return from;
    for (int i = 0; i < (int)layout.stops.size(); i++) {
        const OverviewStop& stop = layout.stops[(size_t)i];
        bool sameRow = stop.rect.y < at.rect.bottom() && at.rect.y < stop.rect.bottom();
        int ahead = (midX(stop.rect) - midX(at.rect)) * across;
        if (i != from && stop.tab == at.tab && sameRow && ahead > 0)
            consider(i, ahead);
    }
    if (best >= 0)
        return best;
    int other = at.tab + across;
    if (other < 0 || other >= TabCount)
        return from;
    int side = across > 0 ? layout.cards[other].x : layout.cards[other].right();
    for (int i = 0; i < (int)layout.stops.size(); i++) {
        const OverviewStop& stop = layout.stops[(size_t)i];
        if (stop.tab == other)
            consider(i, (long long)abs(midY(stop.rect) - midY(at.rect)) * 4 + abs(midX(stop.rect) - side));
    }
    return best >= 0 ? best : from;
}

void App::drawOverview(Canvas& c) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    c.fill(Rect{0, TopBarH, ScreenW, 1}, t.line);
    const Overview& overview = overviewLocked();

    // In line with the cards under it.
    constexpr int Left = Margin, Right = ScreenW - Margin;
    constexpr int BarX = 168, BarW = 832, BarH = OverviewMeterH, MeterGap = OverviewMeterGap;
    c.text(_font, Left, TopBarH + 52.0f, overview.headline, 30, t.text, true);
    bool freeing = std::any_of(overview.meters.begin(), overview.meters.end(), [](const OverviewMeter& m) { return m.frees > 0; });
    if (freeing) {
        // What the accent colour on the bars stands for, said once.
        const char* key = "Can be freed";
        float width = _font.measure(key, 14);
        c.fillRound(Rect{(int)(Right - width) - 22, TopBarH + 39, 12, 12}, 3, t.accent);
        c.textRight(_font, (float)Right, TopBarH + 50.0f, key, 14, t.dim);
    }

    int barY = OverviewMeterTop;
    for (auto& meter : overview.meters) {
        float baseline = barY + 11.0f;
        c.text(_font, Left, baseline, meter.label, 17, t.text);
        drawMeterBar(c, Rect{BarX, barY, BarW, BarH}, meter.free, meter.total, meter.frees);
        // Free now, and free afterwards if anything's to be freed here: the second is what stands out.
        struct Part {
            std::string text;
            Color color;
            bool bold;
        };
        std::vector<Part> parts;
        if (meter.frees > 0)
            parts = {{formatSize(meter.free), t.dim, false}, {"  \xE2\x86\x92  ", t.faint, false}, {formatSize(meter.free + meter.frees), t.accent, true}, {" free", t.dim, false}};
        else
            parts = {{formatSize(meter.free), t.text, false}, {" free", t.dim, false}};
        float width = 0;
        for (auto& part : parts)
            width += _font.measure(part.text, 16, part.bold);
        float x = Right - width;
        for (auto& part : parts)
            x = c.text(_font, x, baseline, part.text, 16, part.color, part.bold);
        barY += MeterGap;
    }

    OverviewLayout layout = overviewLayout(overview);
    int focus = overviewStopIndex(overview, layout);
    drawOverviewCard(c, TabInstalled, overview.cards[0], layout, focus);
    drawOverviewCard(c, TabFiles, overview.cards[1], layout, focus);
}

/// One list: its name and size, then what's ticked to do on it and what that saves, with the button that does it, the one that opens the
/// list to choose, and the games under them that save the most. At the bottom, what's left to install and what's done. A list with nothing
/// to count says why instead. The button X does is filled in on the card the pointer's on, with X on it, and only outlined on the other.
void App::drawOverviewCard(Canvas& c, int tab, const OverviewCard& card, const OverviewLayout& layout, int focus) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    static const char* const ListNames[TabCount] = {"Installed games", "Game files"};
    Rect area = layout.cards[tab], body = layout.bodies[tab];
    c.fillRound(area, 16, t.card);
    c.text(_font, (float)(area.x + CardPad), area.y + 36.0f, ListNames[tab], 19, t.text, true);
    if (card.games > 0) {
        std::string size = format("%d %s  \xC2\xB7  %s", card.games, card.games == 1 ? "game" : "games", formatSize(card.bytes).c_str());
        c.textRight(_font, (float)(area.right() - CardPad), area.y + 36.0f, size, 15, t.dim);
    }
    bool lead = focus >= 0 && focus < (int)layout.stops.size() && layout.stops[(size_t)focus].tab == tab;

    auto focusAt = [&](Rect r, bool focused) {
        if (focused) {
            c.fillRound(r, 12, t.focus);
            c.strokeRound(r, 12, 2, t.accent);
        }
    };
    auto chevron = [&](Rect r, bool focused) {
        float x = r.right() - 22.0f, mid = r.y + r.h / 2.0f;
        Color ink = focused ? t.accent : t.faint;
        c.line(x - 6, mid - 7, x + 1, mid, 2.2f, ink);
        c.line(x + 1, mid, x - 6, mid + 7, 2.2f, ink);
    };

    // What's ticked, and what it saves, which the button under it does. The pointer doesn't stop on it: the buttons are what do something.
    bool hasMain = !card.lines.empty() && OverviewLine::atTop(card.lines[0].kind);
    int seconds = (int)card.lines.size() - (hasMain ? 1 : 0);
    if (hasMain && card.lines[0].kind == OverviewLine::ToDo) {
        const OverviewLine& line = card.lines[0];
        Rect r = layout.summaries[tab];
        float room = r.w - 20 - (line.share > 0.005 ? 170.0f : 20.0f);
        c.textFit(_font, r.x + 20.0f, r.y + 28.0f, line.text, 19, room, t.text);
        if (!line.sub.empty())
            c.textFit(_font, r.x + 20.0f, r.y + 51.0f, line.sub, 15, room, t.dim);
        if (line.share > 0.005) {
            int barRight = r.right() - 20;
            c.textRight(_font, (float)barRight, r.y + 30.0f, format(line.atLeast ? "at least %.0f%%" : "%.0f%%", line.share * 100), 17, t.accent, true);
            drawBar(c, Rect{barRight - 120, r.y + 40, 120, 6}, line.share, t.accent);
        }
    } else if (hasMain && card.lines[0].sources) {
        // The reason, close above the button that says where to look.
        int button = body.y + body.h / 2 + ButtonBelowMiddle;
        drawOverviewReason(c, Rect{body.x, button - 130, body.w, 120}, card.lines[0]);
    } else if (!hasMain && seconds > 0) {
        // Everything on the list is done, or only waits to be installed, which the button under it does.
        bool button = primaryLine(card) >= 0;
        float center = body.x + body.w / 2.0f, mid = body.y + body.h / 2.0f - (button ? 40 : 0);
        drawTick(c, center, mid - 22, 22, true, true);
        // A game that won't start isn't done with, whatever compressing has left, which the line under it says.
        bool wontStart = std::any_of(card.lines.begin(), card.lines.end(), [](const OverviewLine& line) { return line.kind == OverviewLine::WontStart; });
        const char* said = !wontStart ? "Everything here is done" : _settings.compress ? "Nothing left to compress here" : "Nothing left to repack here";
        c.textCenter(_font, center, mid + 30, said, 20, t.text, true);
    }

    for (int index = 0; index < (int)layout.stops.size(); index++) {
        const OverviewStop& stop = layout.stops[(size_t)index];
        if (stop.tab != tab)
            continue;
        const OverviewLine& line = card.lines[(size_t)stop.line];
        bool focused = index == focus;
        Rect r = stop.rect;
        switch (stop.kind) {
            case OverviewStop::Act:
                drawOverviewButton(c, r, actLabel(line), true, lead, focused);
                break;
            case OverviewStop::Choose:
                drawOverviewButton(c, r, "Choose games", false, lead, focused);
                break;
            case OverviewStop::Sources:
                drawOverviewButton(c, r, "Where to look", false, lead, focused);
                break;
            case OverviewStop::Game: {
                // One of the games what's ticked counts, among those saving the most.
                focusAt(r, focused);
                const OverviewGame& game = card.biggest[(size_t)stop.game];
                drawTile(c, smallIcon(game.icon, 36), game.tile, game.name, r.x + 20, r.y + 4, 36, 8);
                float nameX = r.x + 70.0f;
                c.textFit(_font, nameX, r.y + 28.0f, game.name, 16, (r.right() - 46 - 110) - nameX, t.text);
                c.textRight(_font, (float)(r.right() - 46), r.y + 28.0f, formatSize(game.saved), 16, t.dim);
                chevron(r, focused);
                break;
            }
            default:
                if (OverviewLine::atTop(line.kind)) {
                    // Nothing to count: the reason fills the card, and A on it opens the list all the same.
                    focusAt(r, focused);
                    drawOverviewReason(c, r, line);
                    break;
                }
                focusAt(r, focused);
                float glyph = r.x + 31.0f, mid = r.y + SecondLineH / 2.0f;
                if (line.kind == OverviewLine::Done) {
                    drawTick(c, glyph, mid, 11, true, true);
                } else if (line.kind == OverviewLine::NotSure && _analystRunning && _analystMeasuring && _analyzingTab == line.tab) {
                    // Going on now.
                    drawSpinner(c, glyph, mid, 9);
                } else if (line.kind == OverviewLine::NotSure) {
                    // A question in a ring: what a first look couldn't say.
                    c.strokeRound(Rect{(int)glyph - 10, (int)mid - 10, 20, 20}, 10, 2, t.accent);
                    c.textCenter(_font, glyph, mid + 5.5f, "?", 15, t.accent, true);
                } else if (line.kind == OverviewLine::WontStart || line.kind == OverviewLine::Developer) {
                    // Something wrong, which can be put right, or worth knowing before it's done: an exclamation mark in a ring, in the colour
                    // of a warning.
                    c.strokeRound(Rect{(int)glyph - 10, (int)mid - 10, 20, 20}, 10, 2, t.warn);
                    c.textCenter(_font, glyph, mid + 5.5f, "!", 15, t.warn, true);
                } else {
                    // Down into the console: an arrow in a ring.
                    c.strokeRound(Rect{(int)glyph - 10, (int)mid - 10, 20, 20}, 10, 2, t.accent);
                    c.line(glyph, mid - 5.5f, glyph, mid + 5, 2.0f, t.accent);
                    c.line(glyph - 4, mid + 1.5f, glyph, mid + 5.5f, 2.0f, t.accent);
                    c.line(glyph + 4, mid + 1.5f, glyph, mid + 5.5f, 2.0f, t.accent);
                }
                if (line.kind == OverviewLine::ToInstall || line.kind == OverviewLine::WontStart) {
                    // A on it installs them, or offers to fix them, which it says where the arrow to open the list would be.
                    const char* does = line.kind == OverviewLine::ToInstall ? "Install" : "Fix";
                    float word = _font.measure(does, 16, true);
                    c.textFit(_font, r.x + 52.0f, mid + 6, line.text, 18, r.w - 52 - 40.0f - word, t.text);
                    c.textRight(_font, (float)(r.right() - 20), mid + 6, does, 16, t.accent, true);
                } else if (line.kind == OverviewLine::NotSure) {
                    // How long it has left, where the arrow would be, worked out as it's drawn, as it goes down while a game is read. A on it
                    // says what it is.
                    std::string sub = _settings.thorough && !line.sub.empty() ? measureTimeLocked(line.tab) : line.sub;
                    float left = sub.empty() ? 0 : _font.measure(sub, 15);
                    c.textFit(_font, r.x + 52.0f, mid + 6, line.text, 18, r.w - 52 - 40.0f - left, t.text);
                    if (!sub.empty())
                        c.textRight(_font, (float)(r.right() - 20), mid + 6, sub, 15, t.dim);
                } else {
                    c.textFit(_font, r.x + 52.0f, mid + 6, line.text, 18, r.w - 52 - 50.0f, t.text);
                    chevron(r, focused);
                }
                break;
        }
        // A tap puts the pointer there, and a second one presses it.
        _hits.push_back(Hit{r, [this, stop, line, focused] {
            pointOverviewAt(stop, line);
            _dirty = true;
            if (focused)
                pressOverviewStop(stop, line);
        }});
    }
    if (seconds > 0)
        c.fill(Rect{area.x + CardPad, layout.secondTop[tab] - 6, area.w - CardPad * 2, 1}, t.line);
}

/// A button that says what it does. The one that does what the card is there for is filled in where the pointer is, with X on it, as X does
/// it from anywhere on the card, and only outlined on the other card, so there's one to look to. The pointer on a button is a ring around it.
void App::drawOverviewButton(Canvas& c, Rect r, const std::string& label, bool primary, bool lead, bool focused) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    bool filled = primary && lead;
    if (filled) {
        c.fillRound(r, 12, t.accent);
    } else if (primary) {
        c.strokeRound(r, 12, 2, t.accent);
    } else {
        c.fillRound(r, 12, t.raised);
    }
    Color ink = filled ? t.onAccent : primary ? t.accent : t.text;
    constexpr float Size = 17, Radius = 12, GlyphGap = 10;
    float width = _font.measure(label, Size, true) + (filled ? Radius * 2 + GlyphGap : 0);
    float x = r.x + (r.w - width) / 2.0f, mid = r.y + r.h / 2.0f;
    if (filled) {
        drawButtonGlyph(c, x + Radius, mid, "X", Radius, t.onAccent, t.accent);
        x += Radius * 2 + GlyphGap;
    }
    c.text(_font, x, mid + Size * 0.36f, label, Size, ink, true);
    if (focused)
        c.strokeRound(Rect{r.x - 5, r.y - 5, r.w + 10, r.h + 10}, 16, 2.5f, t.text);
}

void App::drawOverviewReason(Canvas& c, Rect r, const OverviewLine& line) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    auto detail = line.sub.empty() ? std::vector<std::string>() : wrapText(_font, line.sub, 15, r.w - 80.0f);
    if (detail.size() > 3)
        detail.resize(3);
    float height = 28 + detail.size() * 22.0f + (line.kind == OverviewLine::Looking ? 54 : 0);
    float y = r.y + (r.h - height) / 2 + (line.kind == OverviewLine::Looking ? 54 : 0) + 20;
    float center = r.x + r.w / 2.0f;
    if (line.kind == OverviewLine::Looking)
        drawSpinner(c, center, y - 50, 15);
    c.textCenter(_font, center, y, line.text, 20, t.text, true);
    for (auto& text : detail) {
        y += 22;
        c.textCenter(_font, center, y + 6, text, 15, t.dim);
    }
}

/// What's going on behind the overview, as on the lists. The buttons on the cards say what they do, so all that's down here is A for
/// whatever the pointer's on, and what goes for every screen.
void App::drawOverviewFooter(Canvas& c) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    c.fill(Rect{0, FooterY, ScreenW, 1}, t.line);
    constexpr float Line1 = 671, Line2 = 695;
    constexpr float Width = 440;
    JobKind kind = _jobKind;
    if (_analystRunning) {
        AnalysisShown a = analysisShownLocked();
        c.textFit(_font, Margin, Line1, (a.measuring ? "Measuring " : "Analyzing ") + a.title, 17, Width, t.text, true);
        drawBar(c, Rect{Margin, (int)Line2 - 10, 300, 5}, a.fraction, t.accent);
        c.text(_font, Margin + 312, Line2 - 3, format("%d of %d", a.index, a.count), 14.5f, t.dim);
    } else if (kind == JobKind::Starting || kind == JobKind::Scanning) {
        int tab = _scanningTab;
        c.text(_font, Margin, Line1, tab == TabFiles ? "Looking for game files" : "Looking at what's installed", 17, t.text, true);
        if (kind == JobKind::Scanning && _jobCount > 0)
            c.text(_font, Margin, Line2, format("%d of %d", _jobIndex, _jobCount), 14.5f, t.dim);
    }

    const Overview& overview = overviewLocked();
    OverviewLayout layout = overviewLayout(overview);
    std::vector<Hint> hints;
    if (!layout.stops.empty()) {
        OverviewStop stop = layout.stops[(size_t)overviewStopIndex(overview, layout)];
        OverviewLine line = overview.cards[stop.tab].lines[(size_t)stop.line];
        hints.push_back({"A", "OK", [this, stop, line] { pressOverviewStop(stop, line); }});
    }
    hints.push_back({"+", "Menu", [this] { openMenu(); }});
    hints.push_back({"B", "Quit", [this] { pressQuit(); }});
    drawHints(c, hints);
}

// What a list with nothing on it says instead, which depends on why there's nothing.
void App::drawEmptyList(Canvas& c) {
    std::string where = whereGameFilesAre();
    JobKind kind = _jobKind;
    bool scanning = !_scanned[_tab] || kind == JobKind::Starting || (kind == JobKind::Scanning && _scanningTab == _tab);
    int done = doneHiddenLocked(_tab);
    if (_tab == TabInstalled && !_console)
        drawEmpty(c, "The console's games can't be read", _platform.consoleProblem(), false);
    else if (scanning && _tab == TabInstalled)
        drawEmpty(c, "Looking at what's installed", "", true);
    else if (scanning)
        drawEmpty(c, "Looking for game files", "Going through " + where + " for NSP, NSZ, XCI and XCZ files, and the folders of extracted games.", true);
    else if (_view[_tab] == View::Done)
        drawEmpty(c, "Nothing here is done yet", _settings.compress ? std::string("Games show up here once they're ") + verbed() + "."
                                                                     : std::string("Games show up here once they're repacked, and so do games with no update to make part of them."), false);
    else if (done > 0)
        drawEmpty(c, "Everything here is done", format("%d %s done. They're under Done, at the top of the list.", done, done == 1 ? "game is" : "games are"), false);
    else if (_tab == TabInstalled)
        drawEmpty(c, "No games are installed", _hidden.empty() ? "" : "Games you've hidden can be brought back with the + button.", false);
    else
        drawEmpty(c, "No game files here", "NSP, NSZ, XCI and XCZ files and the folders of extracted games on " + where + " show up here. Where to look, in the + menu, chooses which of those" +
                                               (_settings.filesFolder.empty() ? ", and says which folders are left out." : "."), false);
}

void App::drawFooter(Canvas& c, const std::vector<Row*>& rows) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    c.fill(Rect{0, FooterY, ScreenW, 1}, t.line);

    constexpr float Line1 = 671, Line2 = 695;
    constexpr float Width = 440;
    JobKind kind = _jobKind;
    // A list that hasn't come up yet may only be waiting for another one to give way. What's being analyzed for another list is that list's business.
    bool scanningThis = _scanningTab == _tab && kind == JobKind::Scanning;
    bool looking = kind == JobKind::Starting || scanningThis || !_scanned[_tab];
    // While first looks are taken in the middle of measuring, it's the measuring that's shown (analysisShownLocked).
    AnalysisShown a = analysisShownLocked();
    bool analyzing = _analystRunning && a.tab == _tab && !looking;
    // What's going on for another list, as there's otherwise no telling anything is.
    static const char* const ListNames[] = {"installed games", "game files"};
    bool scanningOther = kind == JobKind::Scanning && _scanningTab != _tab && _scanningTab >= 0 && _scanningTab < TabCount;
    std::string elsewhere;
    if (scanningOther)
        elsewhere = std::string("Also looking through ") + ListNames[_scanningTab.load()];
    else if (_analystRunning && a.tab != _tab)
        elsewhere = (a.measuring ? "Also measuring " : "Also analyzing ") + a.title;

    int ticked = 0, unknown = 0, notSure = 0;
    i64 saved = 0;
    bool atLeast = false;
    for (auto* row : rows) {
        if (!row->ticked || !row->blocked.empty())
            continue;
        ticked++;
        notSure += row->hasEstimate && row->notSure ? 1 : 0;
        if (row->hasEstimate) {
            saved += row->sureSaved();
            atLeast = atLeast || row->estimate.atLeast() || row->notSure;
        } else {
            unknown++;
        }
    }

    if (analyzing) {
        c.textFit(_font, Margin, Line1, (a.measuring ? "Measuring " : "Analyzing ") + a.title, 17, Width, t.text, true);
        drawBar(c, Rect{Margin, (int)Line2 - 10, 300, 5}, a.fraction, t.accent);
        c.text(_font, Margin + 312, Line2 - 3, format("%d of %d", a.index, a.count), 14.5f, t.dim);
    } else if (looking) {
        const char* what = !rows.empty() ? "Bringing the list up to date" : _tab == TabInstalled ? "Looking at what's installed" : "Looking for game files";
        c.text(_font, Margin, Line1, what, 17, t.text, true);
        std::string second = scanningThis && _jobCount > 0 ? format("%d of %d", _jobIndex, _jobCount) : "";
        // It can't start until the one before it is done.
        if (scanningOther)
            second = std::string("After ") + ListNames[_scanningTab.load()];
        else if (_analystRunning)
            second += (second.empty() ? "" : Dot) + std::string(a.measuring ? "Also measuring " : "Also analyzing ") + a.title;
        c.textFit(_font, Margin, Line2, second, 14.5f, Width, t.dim);
    } else if (!rows.empty()) {
        c.text(_font, Margin, Line1, format("%d of %d ticked", ticked, (int)rows.size()), 17, t.text, true);
        std::string second;
        Color color = t.dim;
        bool frees = _tab == TabInstalled && replacesInstalled();
        if (ticked == 0) {
            second = "Press A on a game to tick it";
        } else if (saved > 0) {
            second = atLeast ? format(frees ? "Frees at least %s" : "At least %s smaller", formatSize(saved).c_str())
                             : format(frees ? "Frees %s" : "%s smaller", formatSize(saved).c_str());
            if (unknown > 0)
                second += ", and more to be worked out";
            color = t.accent;
        } else if (!_settings.compress) {
            second = "Repacked as they are, with no compression";
        } else if (unknown > 0) {
            second = "Not analyzed yet";
        } else if (notSure > 0) {
            second = "Not sure yet, ticked: compressed whatever it saves";
        } else {
            second = "Nothing to gain";
        }
        if (!elsewhere.empty())
            second += (second.empty() ? "" : Dot) + elsewhere;
        c.textFit(_font, Margin, Line2, second, 14.5f, Width, color);
    } else if (!elsewhere.empty()) {
        c.textFit(_font, Margin, Line2, elsewhere, 14.5f, Width, t.dim);
    }

    std::vector<Hint> hints;
    if (!rows.empty()) {
        hints.push_back({"A", "Tick", [this] { toggleRow(_focus[_tab]); }});
        hints.push_back({"Y", tickActionLabel(nextTickActionLocked()), [this] { cycleTicks(); }});
        hints.push_back({"X", actionWord(), [this] { pressCompress(); }, ticked > 0});
    }
    hints.push_back({"+", "Menu", [this] { openMenu(); }});
    if (scanningThis)
        hints.push_back({"B", "Stop looking", [this] { stopLooking(); }});
    else
        hints.push_back({"B", "Quit", [this] { pressQuit(); }});
    drawHints(c, hints);
}

// -------------------------------------------------------------------------------------------------------------------
// Other screens

void App::drawOptions(Canvas& c) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    c.fill(Rect{0, TopBarH, ScreenW, 1}, t.line);

    constexpr int RowHeight = 50;
    constexpr int SectionHeight = 36;
    constexpr int ListStart = TopBarH + 4;
    constexpr float LargestValue = 720;
    constexpr float DescriptionW = 860;
    // Room below the list for the longest description, all of it.
    const int descriptionLines = this->descriptionLines(_options, DescriptionW);
    const int footerY = FooterY - (descriptionLines - 2) * 21;
    const int ListEnd = footerY - 2;

    // Where everything goes, to keep what has the focus in sight.
    int height = 0, focusTop = 0;
    {
        std::string section;
        for (size_t i = 0; i < _options.size(); i++) {
            if (_options[i].section != section) {
                section = _options[i].section;
                height += SectionHeight;
            }
            if ((int)i == _optionFocus)
                focusTop = height;
            height += RowHeight;
        }
    }
    double view = ListEnd - ListStart;
    if (_lastOptionFocus != _optionFocus) {
        _lastOptionFocus = _optionFocus;
        // The heading above the first of a section comes into sight with it.
        if (focusTop - SectionHeight < _optionScroll)
            _optionScroll = std::max(focusTop - SectionHeight, 0);
        if (focusTop + RowHeight > _optionScroll + view)
            _optionScroll = focusTop + RowHeight - view;
    }
    _optionScroll = std::max(0.0, std::min(_optionScroll, std::max(0.0, height - view)));

    c.setClip(Rect{0, ListStart, ScreenW, ListEnd - ListStart});
    int y = ListStart - (int)glideTowards(_optionScrollShown, _optionScroll);
    {
        Rect selection{Margin - 12, y + (int)glide(1, focusTop) + 2, ScreenW - (Margin - 12) * 2, RowHeight - 4};
        c.fillRound(selection, 10, t.focus);
        c.strokeRound(selection, 10, 2, t.accent);
    }
    std::string section;
    for (size_t i = 0; i < _options.size(); i++) {
        OptionItem& item = _options[i];
        if (item.section != section) {
            section = item.section;
            c.text(_font, Margin + 8, y + 25.0f, section, 14.5f, t.accent, true);
            y += SectionHeight;
        }
        bool focused = (int)i == _optionFocus;
        Rect area{Margin - 12, y + 2, ScreenW - (Margin - 12) * 2, RowHeight - 4};
        if (y + RowHeight < ListStart || y > ListEnd) {
            y += RowHeight;
            continue;
        }
        c.text(_font, Margin + 8, y + 32.0f, item.label, 18.5f, t.text);

        std::string value = item.value();
        // Every value ends in the same place, the arrows round the one being changed going either side of it.
        float right = ScreenW - Margin - 34.0f;
        float valueWidth = std::min(_font.measure(value, 18.5f, focused), LargestValue);
        c.textFit(_font, right - valueWidth, y + 32.0f, value, 18.5f, LargestValue, focused ? t.accent : t.dim, focused);
        if (focused && !item.action)
            drawChangeArrows(c, right - valueWidth - 18, right + 18, y + RowHeight / 2.0f, t.accent);
        int index = (int)i;
        int top = std::max(area.y, ListStart), bottom = std::min(area.y + area.h, ListEnd);
        if (bottom > top) {
            Rect touchable{area.x, top, area.w, bottom - top};
            _hits.push_back(Hit{touchable, [this, index] {
                if (_optionFocus == index)
                    _options[(size_t)index].change(1);
                _optionFocus = index;
            }});
            if (!item.action) {
                Rect back = touchable;
                back.x = area.x + area.w * 3 / 4;
                back.w = area.w / 8;
                _hits.push_back(Hit{back, [this, index] {
                    if (_optionFocus == index)
                        _options[(size_t)index].change(-1);
                    _optionFocus = index;
                }});
            }
        }
        y += RowHeight;
    }
    c.clearClip();

    if (height > view) {
        int thumb = std::max(40, (int)(view * view / height));
        int thumbY = ListStart + (int)((view - thumb) * (_optionScroll / (height - view)));
        c.fillRound(Rect{ScreenW - 14, thumbY, 4, thumb}, 2, t.faint);
    }

    c.fill(Rect{0, footerY, ScreenW, 1}, t.line);
    drawExplanation(c, Margin, 666.0f - (FooterY - footerY), _options[(size_t)_optionFocus].help, 15, DescriptionW, 21, t.dim, descriptionLines);
    bool acts = _options[(size_t)_optionFocus].action;
    drawHints(c, {{acts ? "A" : "<>", acts ? "Choose" : "Change", [this] { _options[(size_t)_optionFocus].change(1); }}, {"B", "Back", [this] { closeSettings(); }}});
}

/// Its own screen, titled as the folder browser is, with the storage still in sight at the top.
void App::drawSettings(Canvas& c) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    c.text(_font, Margin, 47, "Settings", 24, t.text, true);
    {
        sys::Lock lock(_mutex);
        if (_freeUsb >= 0) {
            drawStorage(c, 770, 140, "SD card", _freeSd, _totalSd, 0);
            drawStorage(c, 930, 140, "Console", _freeNand, _totalNand, 0);
            drawStorage(c, 1090, 140, "USB", _freeUsb, _totalUsb, 0);
        } else {
            drawStorage(c, 830, 190, "SD card", _freeSd, _totalSd, 0);
            drawStorage(c, 1050, 190, "Console", _freeNand, _totalNand, 0);
        }
    }
    drawOptions(c);
}

void App::drawChangeArrows(Canvas& c, float left, float right, float mid, Color ink) {
    c.line(left + 4, mid - 7, left - 3, mid, 2.2f, ink);
    c.line(left - 3, mid, left + 4, mid + 7, 2.2f, ink);
    c.line(right - 4, mid - 7, right + 3, mid, 2.2f, ink);
    c.line(right + 3, mid, right - 4, mid + 7, 2.2f, ink);
}

void App::drawOpening(Canvas& c) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    c.clearClip();
    c.clear(t.background);
    c.textCenter(_font, ScreenW / 2.0f, ScreenH / 2.0f - 6, "hacBrewPackLZ", 31, t.text, true);
    c.textCenter(_font, ScreenW / 2.0f, ScreenH / 2.0f + 30, "Opening\xE2\x80\xA6", 17, t.dim);
}

void App::drawWelcome(Canvas& c) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    constexpr int Left = 140, Width = ScreenW - Left * 2;
    constexpr int SectionH = 30;

    c.text(_font, Left, 70, "Welcome to hacBrewPackLZ", 31, t.text, true);
    float y = c.textWrapped(_font, Left, 110, "It stores games compressed, in the form the firmware itself reads, so they take up less room and play just the same. Tick games with A and press X. The + button has everything else.", 17, Width, 25, t.dim);
    y = c.textWrapped(_font, Left, y + 4, "Games stored this way need sigpatches to start, and updates need making part of them here.", 17, Width, 25, t.warn);

    // Where each one goes, with a heading wherever a section starts. The rows are as tall as there's room for, up to the usual 46, all the
    // same, so that Start stays clear of the line along the bottom.
    int top = (int)y + 4;
    int sections = 0;
    {
        std::string section;
        for (auto& item : _welcome) {
            if (!item.section.empty() && item.section != section)
                sections++;
            section = item.section;
        }
    }
    const int ItemH = std::max(38, std::min(46, (FooterY - 12 - 5 - top - sections * SectionH) / std::max((int)_welcome.size(), 1)));
    std::vector<int> tops;
    {
        int at = top;
        std::string section;
        for (int i = 0; i < (int)_welcome.size(); i++) {
            if (!_welcome[(size_t)i].section.empty() && _welcome[(size_t)i].section != section)
                at += SectionH;
            section = _welcome[(size_t)i].section;
            tops.push_back(at);
            at += ItemH;
        }
    }
    if (_welcomeFocus + 1 < (int)_welcome.size()) {
        Rect selection{Left - 16, (int)glide(2, tops[(size_t)_welcomeFocus]) + 3, Width + 32, ItemH - 6};
        c.fillRound(selection, 10, t.focus);
        c.strokeRound(selection, 10, 2, t.accent);
    } else {
        // The button shows it by itself. Coming back from it, the selection starts where it lands rather than
        // sliding out of the button, which isn't the same shape.
        glide(3, 0);
    }
    std::string section;
    for (int i = 0; i < (int)_welcome.size(); i++) {
        OptionItem& item = _welcome[(size_t)i];
        bool focused = i == _welcomeFocus;
        bool isStart = i + 1 == (int)_welcome.size();
        if (!item.section.empty() && item.section != section)
            c.text(_font, Left + 4, tops[(size_t)i] - 8.0f, item.section, 14.5f, t.accent, true);
        section = item.section;
        Rect area{Left - 16, tops[(size_t)i] + 3, Width + 32, ItemH - 6};
        if (isStart) {
            Rect button{(ScreenW - 300) / 2, area.y + 8, 300, area.h};
            c.fillRound(button, 12, focused ? t.accent : t.raised);
            c.textCenter(_font, ScreenW / 2.0f, button.y + button.h / 2.0f + 7, item.label, 19, focused ? t.onAccent : t.text, focused);
            _hits.push_back(Hit{button, [this] { finishWelcome(); }});
            continue;
        }
        float baseline = area.y + area.h / 2.0f + 7;
        c.text(_font, Left + 4, baseline, item.label, 18.5f, t.text);
        std::string value = item.value();
        constexpr float LargestValue = 560;
        float right = Left + Width - 30.0f;
        float valueWidth = std::min(_font.measure(value, 18.5f, focused), LargestValue);
        c.textFit(_font, right - valueWidth, baseline, value, 18.5f, LargestValue, focused ? t.accent : t.dim, focused);
        if (focused && !item.action)
            drawChangeArrows(c, right - valueWidth - 18, right + 18, area.y + area.h / 2.0f, t.accent);
        _hits.push_back(Hit{area, [this, i] {
            if (_welcomeFocus == i)
                _welcome[(size_t)i].change(1);
            _welcomeFocus = i;
        }});
    }

    // Room for the longest description, all of it, below what's to choose, as far as there's room.
    constexpr float DescriptionW = 800;
    int itemsBottom = tops.empty() ? 0 : tops.back() + ItemH + 14;
    int footerY = std::max(FooterY - (descriptionLines(_welcome, DescriptionW) - 2) * 21, std::min(itemsBottom, FooterY));
    c.fill(Rect{0, footerY, ScreenW, 1}, t.line);
    drawExplanation(c, Margin, 666.0f - (FooterY - footerY), _welcome[(size_t)_welcomeFocus].help, 15, DescriptionW, 21, t.dim, 2 + (FooterY - footerY) / 21);
    bool acts = _welcome[(size_t)_welcomeFocus].action;
    drawHints(c, {{acts ? "A" : "<>", acts ? "Choose" : "Change", [this] { _welcome[(size_t)_welcomeFocus].change(1); }}, {"+", "Start", [this] { finishWelcome(); }}, {"B", "Quit", [this] { pressQuit(); }}});
}

void App::drawBrowse(Canvas& c) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    Browser& browser = *_browser;
    c.textFit(_font, Margin, 40, browser.title, 24, ScreenW - Margin * 2, t.text, true);
    std::string where = browser.path.empty() ? "Choose where to start" : browser.path;
    c.textFit(_font, Margin, 64, where, 15.5f, ScreenW - Margin * 2, t.dim);
    c.fill(Rect{0, TopBarH, ScreenW, 1}, t.line);

    constexpr int EntryH = 56;
    constexpr int ListStart = TopBarH + 2;
    constexpr int ListEnd = FooterY - 2;
    int view = ListEnd - ListStart;
    int count = (int)browser.entries.size();
    double top = browser.focus * (double)EntryH;
    if (browser.focus != browser.lastFocus) {
        browser.lastFocus = browser.focus;
        if (top < browser.scroll)
            browser.scroll = top;
        if (top + EntryH > browser.scroll + view)
            browser.scroll = top + EntryH - view;
    }
    browser.scroll = std::max(0.0, std::min(browser.scroll, std::max(0.0, (double)count * EntryH - view)));

    if (count == 0) {
        drawEmpty(c, browser.path.empty() ? "Nothing to choose from" : "No folders in here", browser.path.empty() ? "" : "This folder can be chosen as it is.", false);
    } else {
        c.setClip(Rect{0, ListStart, ScreenW, view});
        int scrolled = (int)glideTowards(browser.scrollShown, browser.scroll);
        {
            Rect selection{20, ListStart + (int)glide(3, browser.focus * (double)EntryH) - scrolled + 3, ScreenW - 44, EntryH - 6};
            c.fillRound(selection, 10, t.focus);
            c.strokeRound(selection, 10, 2, t.accent);
        }
        for (int i = 0; i < count; i++) {
            int y = ListStart + i * EntryH - scrolled;
            if (y + EntryH < ListStart || y > ListEnd)
                continue;
            const Browser::Entry& entry = browser.entries[(size_t)i];
            // A folder, drawn simply.
            Rect tab{Margin + 2, y + 16, 12, 5};
            Rect body{Margin + 2, y + 20, 28, 19};
            c.fillRound(tab, 2, t.dim);
            c.fillRound(body, 3, entry.note.empty() ? t.dim : t.accent);
            c.textFit(_font, Margin + 44.0f, y + 35.0f, entry.name, 18.5f, 900, t.text);
            if (!entry.note.empty())
                c.textRight(_font, ScreenW - Margin, y + 35.0f, entry.note, 15, t.accent);
            int topEdge = std::max(y, ListStart), bottomEdge = std::min(y + EntryH, ListEnd);
            if (bottomEdge > topEdge) {
                _hits.push_back(Hit{Rect{0, topEdge, ScreenW, bottomEdge - topEdge}, [this, i] {
                    if (!_browser || i >= (int)_browser->entries.size())
                        return;
                    if (_browser->focus == i)
                        browseInto(i);
                    else
                        _browser->focus = i;
                }});
            }
        }
        c.clearClip();
    }

    c.fill(Rect{0, FooterY, ScreenW, 1}, t.line);
    std::vector<Hint> hints;
    if (count > 0) {
        hints.push_back({"A", "Open", [this] {
            if (_browser)
                browseInto(_browser->focus);
        }});
    }
    if (!browser.path.empty()) {
        hints.push_back({"X", "Use this folder", [this] {
            if (_browser)
                browseUse();
        }});
    }
    if (!browser.useDefaultLabel.empty()) {
        hints.push_back({"Y", browser.useDefaultLabel, [this] {
            if (_browser)
                browseUseDefault();
        }});
    }
    hints.push_back({"B", browser.path.empty() ? "Cancel" : "Up", [this] {
        if (_browser)
            browseUp();
    }});
    hints.push_back({"-", "Close", [this] {
        if (_browser)
            closeBrowser();
    }});
    drawHints(c, hints);
}

void App::drawJob(Canvas& c) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    sys::Lock lock(_mutex);
    JobKind kind = _jobKind;
    c.text(_font, Margin, 47, kind == JobKind::Extracting ? "Extracting" : kind == JobKind::Checking ? "Checking" : kind == JobKind::Removing ? "Removing"
                            : kind == JobKind::Fixing ? "Fixing" : verbing(), 24, t.text, true);
    if (_jobCount > 1)
        c.textRight(_font, ScreenW - Margin, 47, format("Game %d of %d", std::max(_jobIndex, 1), _jobCount), 17, t.dim);
    c.fill(Rect{0, TopBarH, ScreenW, 1}, t.line);

    // With more than one game, the list of them goes beside the one being done, and what they come to together goes below it.
    bool several = _jobCount > 1 && !_jobKeys.empty();
    constexpr int Top = TopBarH + 24, CardH = 300, Pad = 24;
    Rect card{Margin, Top, several ? 760 : ScreenW - Margin * 2, CardH};
    c.fillRound(card, 16, t.card);

    constexpr int IconBig = 128;
    int left = card.x + Pad + IconBig + 24;
    int width = card.right() - Pad - left;
    drawTile(c, _jobIcon, _jobTile, _jobTitle, card.x + Pad, card.y + Pad, IconBig, 16);
    c.textFit(_font, (float)left, card.y + 60.0f, _jobTitle, 26, (float)width, t.text, true);
    c.textFit(_font, (float)left, card.y + 88.0f, _jobDetail, 15, (float)width, t.dim);
    c.textFit(_font, (float)left, card.y + 128.0f, _jobLabel, 17, (float)width, t.text);

    bool hasNumbers = _jobTotal > 1024;
    double stepFraction = _jobTotal > 0 ? (double)_jobDone / (double)_jobTotal : 0;
    drawBar(c, Rect{left, card.y + 142, width, 8}, stepFraction, t.accent);
    std::string numbers;
    if (hasNumbers) {
        numbers = format("%s of %s", formatSize(_jobDone).c_str(), formatSize(_jobTotal).c_str());
        if (_jobRate > 0)
            numbers += format("   \xC2\xB7   %.1f MB/s", _jobRate / (1 << 20));
    }
    c.text(_font, (float)left, card.y + 174.0f, numbers, 15, t.dim);
    if (_jobTotal > 0)
        c.textRight(_font, (float)(left + width), card.y + 174.0f, format("%.0f%%", stepFraction * 100), 15, t.dim);

    // The steps a game goes through, along the bottom of its card.
    int steps = (int)_jobSteps.size();
    if (steps > 0) {
        float stepsY = card.y + 227.0f;
        constexpr float StepRadius = 11;
        float x0 = card.x + 70.0f, x1 = card.right() - 70.0f;
        float gap = steps > 1 ? (x1 - x0) / (steps - 1) : 0;
        for (int i = 0; i + 1 < steps; i++)
            c.line(x0 + i * gap + StepRadius + 6, stepsY, x0 + (i + 1) * gap - StepRadius - 6, stepsY, 2, i < _jobStep ? t.accent : t.line);
        for (int i = 0; i < steps; i++) {
            float x = x0 + i * gap;
            if (i < _jobStep) {
                drawTick(c, x, stepsY, StepRadius, true, true);
            } else if (i == _jobStep) {
                c.fillCircle(x, stepsY, StepRadius, t.accent.withAlpha(70));
                c.fillCircle(x, stepsY, StepRadius * 0.45f, t.accent);
            } else {
                drawTick(c, x, stepsY, StepRadius, false, true);
            }
            c.textCenter(_font, x, stepsY + 37, _jobSteps[(size_t)i], 15, i <= _jobStep ? t.text : t.faint);
        }
    }

    // All of it: how far, how long, and what it's freed so far.
    double secondsLeft = 0;
    double overall = overallLocked(&secondsLeft);
    double elapsed = sys::now() - _jobStarted;
    int statsY = card.bottom() + 54;
    if (several) {
        int y = card.bottom() + 52;
        c.text(_font, Margin, (float)y, "All together", 19, t.text, true);
        c.textRight(_font, (float)card.right(), (float)y, format("%.0f%%", overall * 100), 17, t.accent, true);
        drawBar(c, Rect{Margin, y + 16, card.w, 8}, overall, t.accent);
        statsY = y + 78;
    }
    struct Stat {
        const char* label;
        std::string value;
        bool good;
    };
    std::vector<Stat> stats;
    stats.push_back({"Time left", overall > 0.02 && elapsed > 20 ? roughTime(secondsLeft) : "Working it out", false});
    stats.push_back({"So far", roughTime(elapsed), false});
    if (_jobFilesDone > 0)
        stats.push_back({"Files", _jobFilesTotal > 0 ? format("%lld of %lld", (long long)_jobFilesDone, (long long)_jobFilesTotal) : format("%lld so far", (long long)_jobFilesDone), false});
    if (kind == JobKind::Compressing && _jobFreed > 0)
        stats.push_back({"Freed so far", formatSize(_jobFreed), true});
    int statGap = several ? (stats.size() > 3 ? 190 : 240) : 300;
    int statX = Margin;
    for (auto& stat : stats) {
        c.text(_font, (float)statX, (float)statsY, stat.label, 15, t.dim);
        c.text(_font, (float)statX, statsY + 34.0f, stat.value, 24, stat.good ? t.accent : t.text, true);
        statX += statGap;
    }

    if (several) {
        // Every game this time: what each saved once it's done, the one being done, and the rest with what they are now.
        Rect list{card.right() + 20, Top, ScreenW - Margin - card.right() - 20, FooterY - 20 - Top};
        c.fillRound(list, 16, t.card);
        c.text(_font, (float)(list.x + Pad), list.y + 38.0f, "This time", 19, t.text, true);
        c.textRight(_font, (float)(list.right() - Pad), list.y + 38.0f, format("%d games", (int)_jobKeys.size()), 15, t.dim);
        constexpr int EntryH = 52, MoreH = 30;
        int first = list.y + 54;
        int room = (list.bottom() - 16 - first) / EntryH;
        int count = (int)_jobKeys.size();
        int current = std::max(0, std::min(_jobIndex - 1, count - 1));
        int fits = count > room ? std::max(room - 1, 1) : count;
        int start = std::max(0, std::min(current - 2, count - fits));
        for (int i = start; i < count && i < start + fits; i++) {
            const std::string& key = _jobKeys[(size_t)i];
            const ResultLine* done = nullptr;
            for (auto& result : _results)
                done = result.key == key ? &result : done;
            const Row* row = findLocked(key);
            int y = first + (i - start) * EntryH;
            Rect entry{list.x + 12, y, list.w - 24, EntryH - 4};
            bool now = !done && i == current;
            if (now)
                c.fillRound(entry, 10, t.focus);
            std::string name = done ? done->name : row ? row->name : key;
            drawTile(c, smallIcon(done ? done->icon : row ? row->icon : nullptr, 36), done ? done->tile : row ? row->tile : t.raised, name, entry.x + 12, y + 6, 36, 8);
            if (!done && !now)
                c.fillRound(Rect{entry.x + 12, y + 6, 36, 36}, 8, t.card.withAlpha(110));
            float nameX = entry.x + 62.0f, right = (float)(entry.right() - 12);
            if (done) {
                bool saved = done->state == RowState::Done && done->after > 0 && done->after < done->before;
                bool failed = done->state == RowState::Failed;
                std::string said = saved ? formatSize(done->before - done->after) : done->outcome;
                if (failed) {
                    c.fillCircle(right - 10, y + 24.0f, 10, t.bad);
                    c.line(right - 14, y + 20.0f, right - 6, y + 28.0f, 2, t.card);
                    c.line(right - 6, y + 20.0f, right - 14, y + 28.0f, 2, t.card);
                } else if (done->state == RowState::Done) {
                    drawTick(c, right - 10, y + 24.0f, 10, true, true);
                }
                float saidW = _font.measure(said, 16);
                c.textRight(_font, right - 30, y + 30.0f, said, 16, failed ? t.bad : saved ? t.accent : t.dim);
                c.textFit(_font, nameX, y + 30.0f, name, 16, right - 40 - saidW - nameX, t.text);
            } else if (now) {
                drawSpinner(c, right - 10, y + 24.0f, 9);
                c.textFit(_font, nameX, y + 30.0f, name, 16, right - 30 - nameX, t.text, true);
            } else {
                std::string size = row ? formatSize(row->now) : "";
                float sizeW = _font.measure(size, 16);
                c.textRight(_font, right, y + 30.0f, size, 16, t.faint);
                c.textFit(_font, nameX, y + 30.0f, name, 16, right - 16 - sizeW - nameX, t.dim);
            }
        }
        int after = count - (start + fits);
        if (after > 0)
            c.text(_font, list.x + 74.0f, first + fits * EntryH + MoreH - 8.0f, format("and %d more", after), 14.5f, t.faint);
    }

    c.fill(Rect{0, FooterY, ScreenW, 1}, t.line);
    bool replacing = _jobSteps.size() > 2;
    c.textWrapped(_font, Margin, 686, replacing ? (_settings.checkResult ? "The original stays until the new copy has been checked. If the power goes, it's put right next time this opens." : "The original stays until the new copy has been written. If the power goes, it's put right next time this opens.")
                                    : kind == JobKind::Fixing ? "Only the console's record of each game changes. Its files stay as they are." : "The original isn't changed.", 15, 880, 21, t.dim, 2);

    std::vector<Hint> hints;
    if (kind == JobKind::Removing || kind == JobKind::Fixing)
        hints.clear();
    else if (stopAsked())
        hints.push_back({"B", "Stopping", [] {}, false});
    else if (_stopAfterGame)
        hints.push_back({"B", "Stops after this game", [this] { askToStop(); }});
    else
        hints.push_back({"B", "Stop", [this] { askToStop(); }});
    drawHints(c, hints);
}

/// How it went: what's been freed, and where, beside how full each place is now, then every game, those that went wrong first and the
/// rest saving the most first.
void App::drawResults(Canvas& c) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    sys::Lock lock(_mutex);
    c.text(_font, Margin, 47, _resultsTitle, 24, t.text, true);
    c.fill(Rect{0, TopBarH, ScreenW, 1}, t.line);

    // Each place games go, now and when this started: the part in the accent colour is what's been freed.
    struct Place {
        const char* label;
        i64 before, now, total;
    };
    std::vector<Place> places;
    const Place all[] = {{"SD card", _freeBefore[0], _freeSd, _totalSd}, {"Console", _freeBefore[1], _freeNand, _totalNand}, {"USB drive", _freeBefore[2], _freeUsb, _totalUsb}};
    bool anyFreed = false;
    for (auto& place : all) {
        if (place.before >= 0 && place.now >= 0 && place.total > 0) {
            places.push_back(place);
            anyFreed = anyFreed || place.now - place.before >= (1 << 20);
        }
    }
    if (_jobFreed <= 0)
        places.clear();

    // In line with the card under it, and the heading above.
    constexpr int Left = Margin, Right = ScreenW - Margin;
    int top;
    if (_jobFreed > 0) {
        c.text(_font, Left, TopBarH + 52.0f, formatSize(_jobFreed) + " freed", 30, t.text, true);
        if (anyFreed) {
            const char* key = "Freed";
            float keyW = _font.measure(key, 14);
            c.fillRound(Rect{(int)(Right - keyW) - 22, TopBarH + 39, 12, 12}, 3, t.accent);
            c.textRight(_font, (float)Right, TopBarH + 50.0f, key, 14, t.dim);
        }
        c.textFit(_font, Left, TopBarH + 82.0f, _resultsDetail, 16, ScreenW - Left * 2, t.dim);
        int barY = TopBarH + 105;
        for (auto& place : places) {
            float baseline = barY + 11.0f;
            c.text(_font, Left, baseline, place.label, 17, t.text);
            i64 freed = std::max<i64>(place.now - place.before, 0);
            drawMeterBar(c, Rect{168, barY, 832, 12}, place.before, place.total, freed);
            std::vector<std::pair<std::string, Color>> parts;
            if (freed > 0)
                parts = {{"was " + formatSize(place.before), t.dim}, {"  \xE2\x86\x92  ", t.faint}, {formatSize(place.now), t.accent}, {" free", t.dim}};
            else
                parts = {{formatSize(place.now), t.text}, {" free", t.dim}};
            float width = 0;
            for (auto& part : parts)
                width += _font.measure(part.first, 16, part.second.r == t.accent.r && part.second.g == t.accent.g);
            float x = Right - width;
            for (auto& part : parts)
                x = c.text(_font, x, baseline, part.first, 16, part.second, part.second.r == t.accent.r && part.second.g == t.accent.g);
            barY += 40;
        }
        top = places.empty() ? TopBarH + 112 : barY - 40 + 12 + 35;
    } else {
        // Nothing was freed to show: what happened, said in full.
        c.textFit(_font, Left, TopBarH + 52.0f, _resultsDetail, 22, ScreenW - Left * 2, t.text, true);
        top = TopBarH + 84;
    }

    Rect card{Margin, top, ScreenW - Margin * 2, FooterY - 20 - top};
    int count = (int)_results.size();
    if (count == 0) {
        drawEmpty(c, "Nothing was changed", _resultsAdvice, false);
    } else {
        c.fillRound(card, 16, t.card);
        int done = 0, failed = 0;
        for (auto& result : _results) {
            done += result.state == RowState::Done ? 1 : 0;
            failed += result.state == RowState::Failed ? 1 : 0;
        }
        std::string heading = failed > 0 ? format("%d done, %d couldn't be", done, failed) : format("%d done", done);
        c.text(_font, (float)(card.x + 24), card.y + 38.0f, heading, 19, t.text, true);
        // The order only goes by saving when something saved: fixing, removing, checking or extracting doesn't.
        bool anySaved = std::any_of(_results.begin(), _results.end(), [](const ResultLine& r) { return r.state == RowState::Done && r.after > 0 && r.after < r.before; });
        const char* sortedBy = failed > 0 ? "What went wrong first" : anySaved ? "Biggest saving first" : "";
        if (*sortedBy)
            c.textRight(_font, (float)(card.right() - 24), card.y + 38.0f, sortedBy, 15, t.dim);

        // What went wrong first, then the biggest saving, then the rest as they came.
        std::vector<int> order((size_t)count);
        for (int i = 0; i < count; i++)
            order[(size_t)i] = i;
        auto rank = [&](const ResultLine& r) { return r.state == RowState::Failed ? 0 : r.state == RowState::Done ? 1 : 2; };
        auto saving = [&](const ResultLine& r) { return r.state == RowState::Done && r.after > 0 ? r.before - r.after : 0; };
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            const ResultLine& x = _results[(size_t)a];
            const ResultLine& y = _results[(size_t)b];
            if (rank(x) != rank(y))
                return rank(x) < rank(y);
            return saving(x) > saving(y);
        });

        // What went wrong with a game is said in full, over as many as three lines, so its row is as tall as that takes.
        constexpr int ResultH = 64;
        constexpr float RightW = 340;
        constexpr int MessageLine = 19;
        float messageW = card.right() - 24 - RightW - (card.x + 92.0f) + RightW - 140;
        auto messageLines = [&](const ResultLine& r) { return r.message.empty() ? 1 : std::min(3, (int)wrapText(_font, r.message, 14.5f, messageW).size()); };
        auto heightOf = [&](const ResultLine& r) { return ResultH + (messageLines(r) - 1) * MessageLine; };
        int first = card.y + 54;
        int room = card.bottom() - 12 - first;
        // As many from the top as fit, and the top no further down than leaves the last ones filling the card.
        auto fitting = [&](int from) {
            int shown = 0, used = 0;
            for (int k = from; k < count; k++) {
                used += heightOf(_results[(size_t)order[(size_t)k]]);
                if (used > room && shown > 0)
                    break;
                shown++;
            }
            return shown;
        };
        int lastTop = count - 1;
        for (int used = 0; lastTop > 0; lastTop--) {
            used += heightOf(_results[(size_t)order[(size_t)lastTop]]);
            if (used > room) {
                lastTop++;
                break;
            }
        }
        _resultTop = std::max(0, std::min(_resultTop, std::max(lastTop, 0)));
        _resultsShown = std::max(1, fitting(_resultTop));
        int y = first;
        for (int k = _resultTop; k < count && k < _resultTop + _resultsShown; k++) {
            const ResultLine& result = _results[(size_t)order[(size_t)k]];
            int rowY = y;
            y += heightOf(result);
            int y = rowY;
            drawTile(c, smallIcon(result.icon, 44), result.tile, result.name, card.x + 32, y + 8, 44, 9);
            float textX = card.x + 92.0f;
            float textW = card.right() - 24 - RightW - textX;
            bool failed = result.state == RowState::Failed;
            c.textFit(_font, textX, y + 26.0f, result.name, 18, textW + (failed ? RightW - 140 : 0), t.text);
            i64 saved = saving(result);
            if (!result.message.empty()) {
                drawExplanation(c, textX, y + 48.0f, result.message, 14.5f, messageW, MessageLine, failed ? t.bad : t.warn, 3);
            } else if (result.after > 0) {
                c.textFit(_font, textX, y + 48.0f, formatSize(result.before) + "  \xE2\x86\x92  " + formatSize(result.after), 14.5f, textW, t.dim);
            }
            if (saved > 0) {
                // How much smaller, as a bar like the lists have, and what that saved.
                drawBar(c, Rect{card.right() - 24 - 290, y + 26, 160, 6}, (double)saved / (double)std::max<i64>(result.before, 1), t.accent);
                c.textRight(_font, (float)(card.right() - 24), y + 36.0f, formatSize(saved), 17, t.accent, true);
            } else {
                Color color = failed ? t.bad : result.state == RowState::Done ? t.accent : t.dim;
                c.textRight(_font, (float)(card.right() - 24), y + 36.0f, result.outcome, 17, color, true);
            }
        }
        if (count > _resultsShown) {
            int span = room;
            int thumb = std::max(40, span * _resultsShown / count);
            int thumbY = first + (span - thumb) * _resultTop / std::max(count - _resultsShown, 1);
            c.fillRound(Rect{card.right() - 10, thumbY, 4, thumb}, 2, t.faint);
        }
    }

    c.fill(Rect{0, FooterY, ScreenW, 1}, t.line);
    bool anyFailed = std::any_of(_results.begin(), _results.end(), [](const ResultLine& r) { return r.state == RowState::Failed; });
    if (anyFailed)
        c.textFit(_font, Margin, 686, _log ? "What went wrong is also in " + _logPath : std::string("To keep a log of what went wrong, turn it on in More settings"), 15, 900, t.dim);
    // Not "Done", which is a view on the list too, where what this compressed now is.
    drawHints(c, {{"A", "Back to the list", [this] { _screen = Screen::Main; }}});
}

void App::drawNoKeys(Canvas& c) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    c.text(_font, Margin, 46, "hacBrewPackLZ", 23, t.text, true);
    c.fill(Rect{0, TopBarH, ScreenW, 1}, t.line);

    constexpr float Left = 240;
    constexpr float Width = 800;
    c.text(_font, Left, 190, "This needs your console's keys", 29, t.text, true);
    float y = c.textWrapped(_font, Left, 236, "They're what games are encrypted with. They come from your own console and can't be included here. Getting them takes a minute:", 18, Width, 27, t.dim);

    const char* steps[] = {"Restart into your payload launcher and run Lockpick_RCM.", "Choose to dump the keys from the console. They're saved on the SD card.", "Come back here and press A."};
    y += 16;
    int number = 1;
    for (const char* step : steps) {
        c.fillCircle(Left + 14, y - 6, 14, t.raised);
        c.textCenter(_font, Left + 14, y, format("%d", number++), 15, t.text, true);
        c.textFit(_font, Left + 44, y, step, 18, Width - 44, t.text);
        y += 44;
    }
    y += 6;
    auto where = _platform.keyLocations();
    c.textFit(_font, Left, y, "Looked in " + (where.empty() ? std::string() : where[0]), 15, Width, t.faint);
    if (!_keysProblem.empty())
        c.textWrapped(_font, Left, y + 26, _keysProblem, 15, Width, 21, t.warn, 3);

    c.fill(Rect{0, FooterY, ScreenW, 1}, t.line);
    drawHints(c, {{"A", "Try again", [this] { lookForKeysAgain(); }}, {"+", "Quit", [this] { pressQuit(); }}});
}

void App::drawDialog(Canvas& c) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    // Only what's on top can be touched.
    _hits.clear();
    c.fill(Rect{0, 0, ScreenW, ScreenH}, t.scrim);

    Dialog& dialog = *_dialog;
    // A web address goes beside the words as a QR code, white whatever the theme, as that's what phones read best.
    constexpr int QrBox = 210, QrGap = 28;
    if (!dialog.qr.empty() && dialog.qrSize == 0) {
        std::vector<u8> temp(qrcodegen_BUFFER_LEN_MAX), code(qrcodegen_BUFFER_LEN_MAX);
        if (qrcodegen_encodeText(dialog.qr.c_str(), temp.data(), code.data(), qrcodegen_Ecc_MEDIUM, qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, true)) {
            dialog.qrSize = qrcodegen_getSize(code.data());
            dialog.qrModules.resize((size_t)(dialog.qrSize * dialog.qrSize));
            for (int y = 0; y < dialog.qrSize; y++) {
                for (int x = 0; x < dialog.qrSize; x++)
                    dialog.qrModules[(size_t)(y * dialog.qrSize + x)] = qrcodegen_getModule(code.data(), x, y) ? 1 : 0;
            }
        } else {
            dialog.qrSize = -1;
        }
    }
    bool qr = dialog.qrSize > 0;
    const int Width = qr ? 680 + QrBox + QrGap : 680;
    constexpr int Pad = 36;
    constexpr float TextSize = 17, LineH = 25, ParagraphGap = 11;
    constexpr int ButtonH = 50;
    int inner = Width - Pad * 2;
    int textWidth = qr ? inner - QrBox - QrGap : inner;

    std::vector<std::vector<std::string>> paragraphs;
    int height = Pad + 34 + 12;
    int textHeight = 0;
    for (auto& paragraph : dialog.paragraphs) {
        paragraphs.push_back(wrapText(_font, paragraph, TextSize, (float)textWidth));
        textHeight += (int)(paragraphs.back().size() * LineH + ParagraphGap);
    }
    height += qr ? std::max(textHeight, QrBox + 30) : textHeight;
    height += 16 + ButtonH + Pad - 8;

    Rect card{(ScreenW - Width) / 2, std::max((ScreenH - height) / 2, 8), Width, height};
    c.shadow(card, 18, 26, Color{0, 0, 0, 90});
    c.fillRound(card, 18, t.card);

    c.textFit(_font, (float)card.x + Pad, card.y + Pad + 22.0f, dialog.title, 24, (float)inner, t.text, true);
    float y = card.y + Pad + 34 + 12 + 17.0f;
    for (auto& lines : paragraphs) {
        for (auto& line : lines) {
            c.text(_font, (float)card.x + Pad, y, line, TextSize, t.dim);
            y += LineH;
        }
        y += ParagraphGap;
    }
    if (qr) {
        Rect box{card.right() - Pad - QrBox, card.y + Pad + 34 + 12, QrBox, QrBox};
        c.fillRound(box, 10, Color{255, 255, 255, 255});
        // Four modules of white all round, as phones need.
        int module = QrBox / (dialog.qrSize + 8);
        int start = (QrBox - module * dialog.qrSize) / 2;
        for (int my = 0; my < dialog.qrSize; my++) {
            for (int mx = 0; mx < dialog.qrSize; mx++) {
                if (dialog.qrModules[(size_t)(my * dialog.qrSize + mx)])
                    c.fill(Rect{box.x + start + mx * module, box.y + start + my * module, module, module}, Color{0, 0, 0, 255});
            }
        }
        if (!dialog.qrCaption.empty())
            c.textCenter(_font, box.x + QrBox / 2.0f, (float)box.bottom() + 24, dialog.qrCaption, 15, t.dim, false);
    }

    int count = (int)dialog.choices.size();
    constexpr int Gap = 12;
    int buttonW = (inner - Gap * (count - 1)) / count;
    int buttonY = card.bottom() - Pad + 8 - ButtonH;
    for (int i = 0; i < count; i++) {
        Rect button{card.x + Pad + i * (buttonW + Gap), buttonY, buttonW, ButtonH};
        bool focused = i == dialog.focus;
        c.fillRound(button, 12, focused ? t.accent : t.raised);
        c.textCenter(_font, button.x + button.w / 2.0f, button.y + 32.0f, dialog.choices[(size_t)i].label, 18, focused ? t.onAccent : t.text, focused);
        _hits.push_back(Hit{button, [this, i] {
            auto action = _dialog->choices[(size_t)i].action;
            _dialog.reset();
            if (action)
                action();
        }});
    }
}

void App::drawMenuBehind(Canvas& c) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    c.fill(Rect{0, 0, ScreenW, ScreenH}, t.scrim.withAlpha(150));
    constexpr int Width = 520, ItemH = 50, Pad = 10;
    int height = (int)_menu->items.size() * ItemH + Pad * 2;
    c.shadow(Rect{(ScreenW - Width) / 2, (ScreenH - height) / 2, Width, height}, 16, 22, Color{0, 0, 0, 90});
}

void App::drawMenu(Canvas& c) {
    const Theme& t = _dark ? DarkTheme : LightTheme;
    _hits.clear();
    _hits.push_back(Hit{Rect{0, 0, ScreenW, ScreenH}, [this] { _menu.reset(); }});

    Menu& menu = *_menu;
    constexpr int Width = 520, ItemH = 50, Pad = 10;
    int height = (int)menu.items.size() * ItemH + Pad * 2;
    Rect card{(ScreenW - Width) / 2, (ScreenH - height) / 2, Width, height};
    c.fillRound(card, 16, t.card);
    {
        Rect selection{card.x + Pad, card.y + Pad + (int)glide(10 + menu.page, menu.focus * ItemH), Width - Pad * 2, ItemH};
        c.fillRound(selection, 10, t.focus);
        c.strokeRound(selection, 10, 2, t.accent);
    }
    for (int i = 0; i < (int)menu.items.size(); i++) {
        const Menu::Item& entry = menu.items[(size_t)i];
        Rect item{card.x + Pad, card.y + Pad + i * ItemH, Width - Pad * 2, ItemH};
        bool focused = i == menu.focus;
        c.textFit(_font, item.x + 16.0f, item.y + 32.0f, entry.label, 18, item.w - 32.0f, t.text);
        if (entry.value) {
            // What it's set to, with left and right to change it.
            std::string value = entry.value();
            constexpr float ArrowGap = 16;
            float right = (float)item.x + item.w - 30;
            float valueWidth = _font.measure(value, 18, focused);
            Color ink = focused ? t.accent : t.dim;
            c.textRight(_font, right, item.y + 32.0f, value, 18, ink, focused);
            drawChangeArrows(c, right - valueWidth - ArrowGap, right + ArrowGap, item.y + ItemH / 2.0f, ink);
        }
        _hits.push_back(Hit{item, [this, i] {
            Menu::Item& tapped = _menu->items[(size_t)i];
            _menu->focus = i;
            if (tapped.change) {
                tapped.change(1);
                return;
            }
            auto action = tapped.action;
            _menu.reset();
            if (action)
                action();
        }});
    }
}

}  // namespace hbp
