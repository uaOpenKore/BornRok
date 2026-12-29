#include "game/LoginView.hpp"

#include <algorithm>

#include "core/Languages.hpp"
#include "render/SpriteBatch.hpp"
#include "ui/Font.hpp"
#include "ui/UiStyle.hpp"

namespace uaro::loginview {
namespace {
namespace col = ui::color;

float fitted(const Font& font, const std::string& s, float scale, float w) {
    const float tw = font.width(s, scale);
    return tw > w ? scale * w / tw : scale;
}

void buttons(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, const std::string& ok,
             const std::string& back) {
    const float cx = x + kWinW * 0.5f, by = y + kBtnY;
    ui::button(sb, font, in, cx - kBtnGap * 0.5f - kBtnW, by, kBtnW, kBtnH, ok, fitted(font, ok, 0.8f, kBtnW - 10.0f));
    ui::button(sb, font, in, cx + kBtnGap * 0.5f, by, kBtnW, kBtnH, back, fitted(font, back, 0.8f, kBtnW - 10.0f));
}

// Lines of at most `w`: broken at spaces, a word that is too long (or a script without spaces) anywhere.
std::vector<std::string> wrapped(const Font& font, const std::string& s, float scale, float w) {
    std::vector<std::string> out;
    std::string line;
    usize space = std::string::npos;  // the last one in `line`
    for (usize i = 0; i < s.size();) {
        usize n = 1;
        while (i + n < s.size() && (static_cast<unsigned char>(s[i + n]) & 0xC0) == 0x80) ++n;  // a whole letter
        const std::string ch = s.substr(i, n);
        i += n;
        if (!line.empty() && ch != " " && font.width(line + ch, scale) > w) {
            const bool atSpace = space != std::string::npos;
            const std::string rest = atSpace ? line.substr(space + 1) : std::string();
            out.push_back(atSpace ? line.substr(0, space) : line);
            line = rest;
            space = std::string::npos;
        }
        if (ch == " ") space = line.size();
        line += ch;
    }
    if (!line.empty()) out.push_back(line);
    return out;
}

void focusRing(SpriteBatch& sb, float x, float y, float w, float h) {
    ui::style::roundedRing(sb, x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f, 5.0f, 1.5f, col::kAqua);
}
}  // namespace

void service(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y,
             const std::vector<std::string>& names, usize active, const std::string& title, const std::string& ok,
             const std::string& back) {
    ui::frameTitled(sb, font, x, y, kWinW, kWinH, kTitleH, title);
    const float lx = x + kListX, ly = y + kListY, lw = kWinW - 2.0f * kListX, lh = kBtnY - kListY - 5.0f;
    ui::style::roundedFill(sb, lx, ly, lw, lh, 3.0f, col::kWinField);
    for (usize i = 0; i < names.size(); ++i) {
        const float ry = ly + static_cast<float>(i) * kRowH;
        if (i == active) sb.draw(lx + 1.0f, ry + 1.0f, lw - 2.0f, kRowH - 1.0f, col::kWinSelect);
        else if (in.hit(lx, ry, lw, kRowH)) sb.draw(lx + 1.0f, ry + 1.0f, lw - 2.0f, kRowH - 1.0f, col::kWinRowHover);
        font.draw(sb, lx + 5.0f, ry + 4.0f, fitted(font, names[i], 0.9f, lw - 10.0f), col::kWinText, names[i]);
    }
    if (names.empty()) font.draw(sb, lx + 5.0f, ly + 4.0f, 0.9f, col::kError, "no server in sclientinfo.xml");
    ui::style::roundedRing(sb, lx, ly, lw, lh, 3.0f, 1.0f, col::kWinBorder);
    buttons(sb, font, in, x, y, ok, back);
}

void login(SpriteBatch& sb, const Font& font, const InputState& in, float x, float y, const ui::TextField& user,
           const ui::TextField& pass, int focus, double time, const std::string& title, const std::string& userLabel,
           const std::string& passLabel, const std::string& ok, const std::string& back) {
    ui::frameTitled(sb, font, x, y, kWinW, kWinH, kTitleH, title);
    auto label = [&](float fy, const std::string& s) {  // right-aligned to its field
        const float sc = fitted(font, s, 0.95f, kFieldX - 18.0f);
        font.draw(sb, x + kFieldX - 8.0f - font.width(s, sc), y + fy + (kFieldH - 8.0f * sc) * 0.5f, sc, col::kWinText, s);
    };
    label(kIdY, userLabel);
    label(kPassY, passLabel);
    user.draw(sb, font, x + kFieldX, y + kIdY, kFieldW, kFieldH, focus == 0, time);
    pass.draw(sb, font, x + kFieldX, y + kPassY, kFieldW, kFieldH, focus == 1, time);
    buttons(sb, font, in, x, y, ok, back);
}

int language(SpriteBatch& sb, const Font& font, const InputState& in, float W, float H, const LanguageAsk& t,
             bool listOpen, int focus, int current, bool never) {
    constexpr float pad = 14.0f, bh = 24.0f, gap = 6.0f, bodySc = 1.0f, nowSc = 0.85f, boxH = 18.0f;
    int picked = -1;
    if (listOpen) {
        constexpr float cw = 116.0f, rh = 20.0f;
        constexpr int rows = (kUiLanguageCount + kLangCols - 1) / kLangCols;
        const float w = pad * 2.0f + cw * kLangCols, listH = rh * static_cast<float>(rows);
        const float h = kTitleH + 8.0f + listH + 10.0f + bh + 10.0f;
        const float x = (W - w) * 0.5f, y = (H - h) * 0.5f, ly = y + kTitleH + 8.0f;
        ui::frameTitled(sb, font, x, y, w, h, kTitleH, t.title);
        ui::style::roundedFill(sb, x + pad, ly, w - pad * 2.0f, listH, 3.0f, col::kWinField);
        for (int i = 0; i < kUiLanguageCount; ++i) {
            const float cx = x + pad + cw * static_cast<float>(i % kLangCols), cy = ly + rh * static_cast<float>(i / kLangCols);
            const std::string name = kUiLanguages[i].name;
            const bool over = in.hit(cx, cy, cw, rh);
            if (i == current) sb.draw(cx + 1.0f, cy + 1.0f, cw - 2.0f, rh - 2.0f, col::kWinSelect);
            else if (over) sb.draw(cx + 1.0f, cy + 1.0f, cw - 2.0f, rh - 2.0f, col::kWinRowHover);
            const float sc = fitted(font, name, 0.95f, cw - 14.0f);
            font.draw(sb, cx + 7.0f, cy + (rh - 8.0f * sc) * 0.5f, sc, col::kWinText, name);
            if (i == focus) focusRing(sb, cx + 2.0f, cy + 2.0f, cw - 4.0f, rh - 4.0f);
            if (over && in.mousePressed) {
                ui::markButtonClicked();
                picked = i;
            }
        }
        ui::style::roundedRing(sb, x + pad, ly, w - pad * 2.0f, listH, 3.0f, 1.0f, col::kWinBorder);
        const float bw = 130.0f, bx = x + (w - bw) * 0.5f, by = ly + listH + 10.0f;
        if (ui::button(sb, font, in, bx, by, bw, bh, t.back, fitted(font, t.back, 0.9f, bw - 12.0f))) picked = kUiLanguageCount;
        if (focus == kUiLanguageCount) focusRing(sb, bx, by, bw, bh);
        return picked;
    }
    const float w = 340.0f, iw = w - pad * 2.0f, lh = font.lineHeight(bodySc), nh = font.lineHeight(nowSc);
    const std::vector<std::string> body = wrapped(font, t.body, bodySc, iw), now = wrapped(font, t.bodyNow, nowSc, iw);
    const float textH = lh * static_cast<float>(body.size()) + 6.0f + nh * static_cast<float>(now.size());
    const float h = kTitleH + 10.0f + textH + 10.0f + (bh + gap) * static_cast<float>(AskNever) + boxH + 10.0f;
    const float x = (W - w) * 0.5f, y = (H - h) * 0.5f;
    ui::frameTitled(sb, font, x, y, w, h, kTitleH, t.title);
    float ty = y + kTitleH + 10.0f;
    for (const std::string& s : body) {
        font.draw(sb, x + (w - font.width(s, bodySc)) * 0.5f, ty, bodySc, col::kWinText, s);
        ty += lh;
    }
    ty += 6.0f;
    for (const std::string& s : now) {
        font.draw(sb, x + (w - font.width(s, nowSc)) * 0.5f, ty, nowSc, col::kWinTextDim, s);
        ty += nh;
    }
    ty += 10.0f;
    const std::string* const words[AskNever] = {&t.doSwitch, &t.list, &t.cancel};
    for (int i = 0; i < AskNever; ++i) {
        if (ui::button(sb, font, in, x + pad, ty, iw, bh, *words[i], fitted(font, *words[i], 0.95f, iw - 16.0f))) picked = i;
        if (i == focus) focusRing(sb, x + pad, ty, iw, bh);
        ty += bh + gap;
    }
    constexpr float box = 12.0f;
    const float sc = fitted(font, t.never, 0.9f, iw - box - 8.0f), rowW = box + 6.0f + font.width(t.never, sc);
    const float bx = x + (w - rowW) * 0.5f, by = ty + (boxH - box) * 0.5f;
    const bool over = in.hit(bx - 4.0f, ty, rowW + 8.0f, boxH);
    ui::style::roundedFill(sb, bx, by, box, box, 2.0f, over ? col::kWinButtonHi : col::kWinField);
    if (never) ui::style::roundedFill(sb, bx + 3.0f, by + 3.0f, box - 6.0f, box - 6.0f, 1.5f, col::kAqua);
    ui::style::roundedRing(sb, bx, by, box, box, 2.0f, 1.0f, col::kWinRing);
    font.draw(sb, bx + box + 6.0f, ty + (boxH - 8.0f * sc) * 0.5f, sc, col::kWinText, t.never);
    if (focus == AskNever) focusRing(sb, bx - 2.0f, ty, rowW + 4.0f, boxH);
    if (over && in.mousePressed) {
        ui::markButtonClicked();
        picked = AskNever;
    }
    return picked;
}

}  // namespace uaro::loginview
