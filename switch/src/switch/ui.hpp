#pragma once

#include <SDL2/SDL.h>

#include <string>
#include <vector>

#include "gfx.hpp"

// Visual layer of the ZERODROID menus: palette plus reusable widgets.
// Everything here only draws; input and state stay in main.cpp.
namespace gnx::ui {

using gfx::Color;
using gfx::FontSize;
using gfx::Gfx;

// Palette: deep navy background, warm orange accent (easy to retheme here).
constexpr Color kBgTop{9, 12, 20};
constexpr Color kBgBottom{20, 25, 42};
constexpr Color kBarFill{12, 16, 28, 235};
constexpr Color kPanel{25, 31, 49, 240};
constexpr Color kPanelHi{36, 44, 70, 250};
constexpr Color kPanelLine{52, 62, 94};
constexpr Color kAccent{255, 122, 26};
constexpr Color kAccentHi{255, 165, 92};
constexpr Color kAccentDeep{150, 62, 8};
constexpr Color kGreen{34, 197, 94};
constexpr Color kText{244, 246, 250};
constexpr Color kTextDim{150, 160, 184};
constexpr Color kFaint{96, 106, 132};
constexpr Color kWarn{251, 191, 36};
constexpr Color kError{239, 68, 68};
constexpr Color kErrorDeep{80, 28, 36};

constexpr Color with_alpha(Color c, Uint8 a) { return Color{c.r, c.g, c.b, a}; }

struct Hint {
    std::string key;    // button glyph, e.g. "A", "ZL", "D-PAD"
    std::string label;  // what it does
};

void draw_background(Gfx& gfx);

// Top bar with logo + wordmark. Returns the x where the bar content can
// continue (right of the brand block).
int draw_brand_bar(Gfx& gfx, const std::string& version);

void draw_panel(Gfx& gfx, const SDL_Rect& rect, int radius = 28,
                Color fill = kPanel, Color line = kPanelLine,
                bool with_shadow = true);

// Button glyph (round for one char, pill for longer). Returns its width.
int draw_badge(Gfx& gfx, int x, int y, const std::string& key, int height = 40,
               Color fill = Color{255, 255, 255, 34},
               Color fg = kText);
int badge_width(Gfx& gfx, const std::string& key, int height = 40);

// Footer: bottom bar with the hint list. Optional right-aligned text.
void draw_footer(Gfx& gfx, const std::vector<Hint>& hints,
                 const std::string& right_text = "");

void draw_spinner(Gfx& gfx, int cx, int cy, int radius, Uint32 ticks,
                  Color color = kAccent);
void draw_progress_sweep(Gfx& gfx, const SDL_Rect& track, Uint32 ticks,
                         Color color = kAccent);

void draw_toggle(Gfx& gfx, int x, int y, bool on);

// Settings-style row container (focused rows get an accent outline).
void draw_row(Gfx& gfx, const SDL_Rect& rect, bool focused,
              Color focus_color = kAccent, Color fill_override = Color{0, 0, 0, 0});

// Segmented / chip label (tab, value chip).
void draw_chip(Gfx& gfx, const SDL_Rect& rect, const std::string& label,
               bool active, FontSize size = FontSize::Small);

// Solid action button with an optional button glyph on its left.
void draw_button(Gfx& gfx, const SDL_Rect& rect, const std::string& label,
                 const std::string& key, Color fill, Color fg = kText);

// Draws a texture center-cropped to the destination rect.
void draw_cover(SDL_Renderer* renderer, SDL_Texture* texture,
                const SDL_Rect& destination);

struct GameCardInfo {
    SDL_Texture* cover = nullptr;
    std::string title;
    std::string subtitle;
    std::string cover_message;  // shown when there is no texture
    bool selected = false;
    bool favorite = false;
};

// Standard card size used by the library grid.
void draw_game_card(Gfx& gfx, SDL_Renderer* renderer, const SDL_Rect& rect,
                    const GameCardInfo& info, Uint32 ticks);

// Truncates with "..." so text never overflows a given width.
std::string fit(Gfx& gfx, const std::string& text, int max_width,
                FontSize size = FontSize::Small);

}  // namespace gnx::ui
