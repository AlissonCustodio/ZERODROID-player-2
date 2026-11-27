#include "ui.hpp"

#include <algorithm>
#include <cmath>

namespace gnx::ui {

namespace {
constexpr double kPi = 3.14159265358979323846;

Uint8 pulse_alpha(Uint32 ticks, int lo, int hi) {
    const double s = 0.5 + 0.5 * std::sin(static_cast<double>(ticks) / 260.0);
    return static_cast<Uint8>(lo + (hi - lo) * s);
}
}  // namespace

void draw_background(Gfx& gfx) {
    gfx.fill_gradient_v({0, 0, gfx::kWidth, gfx::kHeight}, kBgTop, kBgBottom, 6);
    // Soft warm glow in the top-right corner, like a cloud-gaming hero.
    for (int i = 0; i < 9; ++i) {
        const int r = 120 + i * 70;
        gfx.fill_circle(1700, 60, r, Color{255, 122, 26, 4});
    }
}

int draw_brand_bar(Gfx& gfx, const std::string& version) {
    gfx.fill({0, 0, gfx::kWidth, 104}, kBarFill);
    gfx.fill({0, 104, gfx::kWidth, 2}, with_alpha(kPanelLine, 140));

    const SDL_Rect logo = {60, 24, 56, 56};
    gfx.fill_round(logo, 16, kAccent);
    gfx.fill_round({logo.x + 3, logo.y + 3, logo.w - 6, 24}, 13,
                   Color{255, 255, 255, 36});
    gfx.text_centered("Z", logo.x + logo.w / 2, logo.y + 6, FontSize::Title,
                      Color{20, 12, 4});

    gfx.text("Switch Boosteroid", 134, 18, FontSize::Body, kText);
    gfx.text(version.empty() ? std::string("Cloud Gaming")
                             : "Cloud Gaming  v" + version,
             134, 56, FontSize::Small, kTextDim);
    return 134 + std::max(gfx.text_width("Switch Boosteroid", FontSize::Body),
                          gfx.text_width("Cloud Gaming  v" + version,
                                         FontSize::Small));
}

void draw_panel(Gfx& gfx, const SDL_Rect& rect, int radius, Color fill,
                Color line, bool with_shadow) {
    if (with_shadow) gfx.shadow(rect, radius, 22, 110);
    gfx.fill_round(rect, radius, fill);
    gfx.stroke_round(rect, radius, 2, line);
}

int badge_width(Gfx& gfx, const std::string& key, int height) {
    if (key.size() <= 1) return height;
    return gfx.text_width(key, FontSize::Small) + 28;
}

int draw_badge(Gfx& gfx, int x, int y, const std::string& key, int height,
               Color fill, Color fg) {
    const int w = badge_width(gfx, key, height);
    if (key.size() <= 1) {
        gfx.fill_circle(x + w / 2, y + height / 2, height / 2, fill);
    } else {
        gfx.fill_round({x, y, w, height}, height / 2, fill);
    }
    gfx.text_centered(key, x + w / 2, y + (height - 26) / 2 - 2,
                      FontSize::Small, fg);
    return w;
}

void draw_footer(Gfx& gfx, const std::vector<Hint>& hints,
                 const std::string& right_text) {
    const int y = gfx::kHeight - 76;
    gfx.fill({0, y, gfx::kWidth, 76}, kBarFill);
    gfx.fill({0, y, gfx::kWidth, 2}, with_alpha(kPanelLine, 140));
    int x = 60;
    for (const Hint& hint : hints) {
        x += draw_badge(gfx, x, y + 17, hint.key, 42) + 12;
        x += gfx.text(hint.label, x, y + 20, FontSize::Small, kTextDim) + 44;
    }
    if (!right_text.empty()) {
        gfx.text_right(right_text, gfx::kWidth - 60, y + 20, FontSize::Small,
                       kTextDim);
    }
}

void draw_spinner(Gfx& gfx, int cx, int cy, int radius, Uint32 ticks,
                  Color color) {
    constexpr int kDots = 12;
    const int head = static_cast<int>((ticks / 90) % kDots);
    const int dot = std::max(3, radius / 7);
    for (int i = 0; i < kDots; ++i) {
        const double a = 2.0 * kPi * i / kDots - kPi / 2;
        const int age = (head - i + kDots) % kDots;
        const Uint8 alpha = static_cast<Uint8>(255 - age * 20);
        gfx.fill_circle(cx + static_cast<int>(std::lround(std::cos(a) * radius)),
                        cy + static_cast<int>(std::lround(std::sin(a) * radius)),
                        dot, with_alpha(color, alpha));
    }
}

void draw_progress_sweep(Gfx& gfx, const SDL_Rect& track, Uint32 ticks,
                         Color color) {
    gfx.fill_round(track, track.h / 2, Color{255, 255, 255, 22});
    const int bar_w = track.w / 4;
    const int span = track.w + bar_w;
    const int pos = static_cast<int>((ticks / 3) % span) - bar_w;
    const int x0 = std::max(track.x, track.x + pos);
    const int x1 = std::min(track.x + track.w, track.x + pos + bar_w);
    if (x1 > x0) {
        gfx.fill_round({x0, track.y, x1 - x0, track.h}, track.h / 2, color);
    }
}

void draw_toggle(Gfx& gfx, int x, int y, bool on) {
    const SDL_Rect track = {x, y, 96, 48};
    gfx.fill_round(track, 24, on ? kGreen : Color{70, 78, 104});
    const int knob_x = on ? x + 96 - 24 - 20 : x + 4;
    gfx.fill_circle(knob_x + 20, y + 24, 20, kText);
}

void draw_row(Gfx& gfx, const SDL_Rect& rect, bool focused, Color focus_color,
              Color fill_override) {
    Color fill = focused ? kPanelHi : Color{32, 39, 62, 235};
    if (fill_override.a != 0) fill = fill_override;
    gfx.fill_round(rect, 20, fill);
    if (focused) {
        gfx.stroke_round(rect, 20, 3, focus_color);
    } else {
        gfx.stroke_round(rect, 20, 1, with_alpha(kPanelLine, 160));
    }
}

void draw_chip(Gfx& gfx, const SDL_Rect& rect, const std::string& label,
               bool active, FontSize size) {
    if (active) {
        gfx.fill_round(rect, rect.h / 2, kAccent);
    } else {
        gfx.fill_round(rect, rect.h / 2, Color{255, 255, 255, 16});
    }
    const int text_h = size == FontSize::Small ? 26 : 34;
    gfx.text_centered(label, rect.x + rect.w / 2,
                      rect.y + (rect.h - text_h) / 2 - 2, size,
                      active ? Color{22, 12, 4} : kTextDim);
}

void draw_button(Gfx& gfx, const SDL_Rect& rect, const std::string& label,
                 const std::string& key, Color fill, Color fg) {
    gfx.fill_round(rect, rect.h / 2, fill);
    int content_w = gfx.text_width(label, FontSize::Body);
    int badge_w = 0;
    if (!key.empty()) badge_w = badge_width(gfx, key, rect.h - 24) + 14;
    int x = rect.x + (rect.w - content_w - badge_w) / 2;
    if (!key.empty()) {
        draw_badge(gfx, x, rect.y + 12, key, rect.h - 24, Color{0, 0, 0, 56},
                   fg);
        x += badge_w;
    }
    gfx.text(label, x, rect.y + (rect.h - 34) / 2 - 3, FontSize::Body, fg);
}

void draw_cover(SDL_Renderer* renderer, SDL_Texture* texture,
                const SDL_Rect& destination) {
    if (!renderer || !texture) return;
    int width = 0;
    int height = 0;
    if (SDL_QueryTexture(texture, nullptr, nullptr, &width, &height) != 0 ||
        width <= 0 || height <= 0) {
        return;
    }
    SDL_Rect source{0, 0, width, height};
    const long long source_ratio = static_cast<long long>(width) * destination.h;
    const long long target_ratio = static_cast<long long>(height) * destination.w;
    if (source_ratio > target_ratio) {
        source.w = std::max(1, height * destination.w / destination.h);
        source.x = (width - source.w) / 2;
    } else if (source_ratio < target_ratio) {
        source.h = std::max(1, width * destination.h / destination.w);
        source.y = (height - source.h) / 2;
    }
    SDL_RenderCopy(renderer, texture, &source, &destination);
}

std::string fit(Gfx& gfx, const std::string& text, int max_width,
                FontSize size) {
    if (gfx.text_width(text, size) <= max_width) return text;
    std::string shortened = text;
    constexpr const char* suffix = "...";
    while (!shortened.empty() &&
           gfx.text_width(shortened + suffix, size) > max_width) {
        std::size_t previous = shortened.size() - 1;
        while (previous > 0 &&
               (static_cast<unsigned char>(shortened[previous]) & 0xc0U) == 0x80U) {
            --previous;
        }
        shortened.erase(previous);
    }
    return shortened + suffix;
}

void draw_game_card(Gfx& gfx, SDL_Renderer* renderer, const SDL_Rect& rect,
                    const GameCardInfo& info, Uint32 ticks) {
    constexpr int kRadius = 22;
    constexpr int kPad = 10;
    const Color card_fill = info.selected ? Color{36, 44, 70, 255} : Color{25, 31, 49, 255};

    if (info.selected) {
        gfx.shadow(rect, kRadius, 26, 150);
        // Pulsing orange halo behind the focused card.
        const Uint8 a = pulse_alpha(ticks, 70, 150);
        SDL_Rect halo = {rect.x - 7, rect.y - 7, rect.w + 14, rect.h + 14};
        gfx.fill_round(halo, kRadius + 7, with_alpha(kAccent, a));
    }
    gfx.fill_round(rect, kRadius, card_fill);

    const SDL_Rect cover = {rect.x + kPad, rect.y + kPad, rect.w - 2 * kPad,
                            (rect.w - 2 * kPad) * 9 / 16};
    if (info.cover) {
        draw_cover(renderer, info.cover, cover);
    } else {
        gfx.fill(cover, Color{18, 23, 38});
        gfx.text_centered(info.cover_message, cover.x + cover.w / 2,
                          cover.y + cover.h / 2 - 16, FontSize::Small, kFaint);
    }
    // Round the cover corners by repainting the outside of each arc.
    gfx.mask_corners(cover, 14, card_fill, true, true);

    if (info.favorite) {
        const SDL_Rect chip = {cover.x + cover.w - 74, cover.y + 12, 62, 34};
        gfx.fill_round(chip, 17, with_alpha(kAccent, 235));
        gfx.text_centered("FAV", chip.x + chip.w / 2, chip.y + 2,
                          FontSize::Small, Color{22, 12, 4});
    }

    const int text_x = rect.x + kPad + 6;
    const int text_w = rect.w - 2 * kPad - 12;
    gfx.text(fit(gfx, info.title, text_w, FontSize::Small), text_x,
             cover.y + cover.h + 12, FontSize::Small, kText);
    gfx.text(fit(gfx, info.subtitle, text_w, FontSize::Small), text_x,
             cover.y + cover.h + 46, FontSize::Small,
             info.selected ? kAccentHi : kFaint);

    if (info.selected) gfx.stroke_round(rect, kRadius, 3, kAccent);
}

}  // namespace gnx::ui
