#include "gfx.hpp"

#include <SDL2/SDL_image.h>

#ifdef __SWITCH__
#include <switch.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace gnx::gfx {

namespace {
constexpr int kFontPx[5] = {26, 34, 54, 100, 30};

// Horizontal inset of a rounded corner at row k (0 = outermost row).
int corner_inset(int radius, int k) {
    const double dy = radius - k - 0.5;
    const double dx = std::sqrt(static_cast<double>(radius) * radius - dy * dy);
    const int inset = radius - static_cast<int>(std::lround(dx));
    return inset < 0 ? 0 : inset;
}
}

bool Gfx::init() {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO |
                 SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return false;
    }
    if (TTF_Init() != 0) return false;
    IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG | IMG_INIT_WEBP);

    window_ = SDL_CreateWindow("Switch Boosteroid", SDL_WINDOWPOS_CENTERED,
                               SDL_WINDOWPOS_CENTERED, kWidth, kHeight,
                               SDL_WINDOW_SHOWN);
    if (!window_) return false;
    renderer_ = SDL_CreateRenderer(
        window_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer_) return false;
    SDL_RenderSetLogicalSize(renderer_, kWidth, kHeight);
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);

#ifdef __SWITCH__
    PlFontData shared_font;
    if (R_SUCCEEDED(plGetSharedFontByType(&shared_font,
                                          PlSharedFontType_Standard))) {
        // One TTF handle per size: the old code reused a single size for
        // every text, which made the whole UI look flat.
        auto open = [&](int px) -> TTF_Font* {
            SDL_RWops* rw = SDL_RWFromConstMem(shared_font.address,
                                               shared_font.size);
            return rw ? TTF_OpenFontRW(rw, 1, px) : nullptr;
        };
        font_small_ = open(kFontPx[0]);
        font_body_ = open(kFontPx[1]);
        font_title_ = open(kFontPx[2]);
        font_huge_ = open(kFontPx[3]);
        font_note_ = open(kFontPx[4]);
    }
#endif
    return true;
}

void Gfx::shutdown() {
    for (auto& [key, tex] : text_cache_) {
        if (tex) SDL_DestroyTexture(tex);
    }
    text_cache_.clear();
    if (font_small_) TTF_CloseFont(font_small_);
    if (font_body_) TTF_CloseFont(font_body_);
    if (font_title_) TTF_CloseFont(font_title_);
    if (font_huge_) TTF_CloseFont(font_huge_);
    if (font_note_) TTF_CloseFont(font_note_);
    font_small_ = font_body_ = font_title_ = font_huge_ = font_note_ = nullptr;
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    IMG_Quit();
    TTF_Quit();
    SDL_Quit();
}

bool Gfx::resume() {
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) return false;
    window_ = SDL_CreateWindow("ZERODROID", SDL_WINDOWPOS_CENTERED,
                               SDL_WINDOWPOS_CENTERED, kWidth, kHeight,
                               SDL_WINDOW_SHOWN);
    if (!window_) return false;
    renderer_ = SDL_CreateRenderer(
        window_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer_) return false;
    SDL_RenderSetLogicalSize(renderer_, kWidth, kHeight);
    return true;
}

void Gfx::suspend() {
    for (auto& [key, tex] : text_cache_) {
        if (tex) SDL_DestroyTexture(tex);
    }
    text_cache_.clear();
    if (renderer_) SDL_DestroyRenderer(renderer_), renderer_ = nullptr;
    if (window_) SDL_DestroyWindow(window_), window_ = nullptr;
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

void Gfx::begin_frame() {
    SDL_SetRenderDrawColor(renderer_, kBg.r, kBg.g, kBg.b, kBg.a);
    SDL_RenderClear(renderer_);
}

void Gfx::end_frame() {
    SDL_RenderPresent(renderer_);
}

void Gfx::fill(const SDL_Rect& rect, Color color) {
    SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);
    SDL_RenderFillRect(renderer_, &rect);
}

void Gfx::fill_round(const SDL_Rect& rect, int radius, Color color) {
    if (!renderer_ || rect.w <= 0 || rect.h <= 0) return;
    radius = std::max(0, std::min(radius, std::min(rect.w, rect.h) / 2));
    if (radius == 0) {
        fill(rect, color);
        return;
    }
    SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);
    for (int k = 0; k < radius; ++k) {
        const int inset = corner_inset(radius, k);
        SDL_Rect top = {rect.x + inset, rect.y + k, rect.w - 2 * inset, 1};
        SDL_Rect bottom = {rect.x + inset, rect.y + rect.h - 1 - k,
                           rect.w - 2 * inset, 1};
        SDL_RenderFillRect(renderer_, &top);
        SDL_RenderFillRect(renderer_, &bottom);
    }
    if (rect.h > 2 * radius) {
        SDL_Rect mid = {rect.x, rect.y + radius, rect.w, rect.h - 2 * radius};
        SDL_RenderFillRect(renderer_, &mid);
    }
}

void Gfx::stroke_round(const SDL_Rect& rect, int radius, int thickness,
                       Color color) {
    if (!renderer_ || rect.w <= 0 || rect.h <= 0) return;
    radius = std::max(1, std::min(radius, std::min(rect.w, rect.h) / 2));
    const int t = std::max(1, std::min(thickness, radius));
    SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);
    const int inner_radius = radius - t;
    for (int k = 0; k < radius; ++k) {
        const int outer = corner_inset(radius, k);
        SDL_Rect a, b;
        if (k < t) {
            a = {rect.x + outer, rect.y + k, rect.w - 2 * outer, 1};
            b = {rect.x + outer, rect.y + rect.h - 1 - k, rect.w - 2 * outer, 1};
            SDL_RenderFillRect(renderer_, &a);
            SDL_RenderFillRect(renderer_, &b);
        } else {
            const int inner = t + (inner_radius > 0
                ? corner_inset(inner_radius, k - t) : 0);
            const int span = std::max(1, inner - outer);
            SDL_Rect l1 = {rect.x + outer, rect.y + k, span, 1};
            SDL_Rect r1 = {rect.x + rect.w - outer - span, rect.y + k, span, 1};
            SDL_Rect l2 = {rect.x + outer, rect.y + rect.h - 1 - k, span, 1};
            SDL_Rect r2 = {rect.x + rect.w - outer - span,
                           rect.y + rect.h - 1 - k, span, 1};
            SDL_RenderFillRect(renderer_, &l1);
            SDL_RenderFillRect(renderer_, &r1);
            SDL_RenderFillRect(renderer_, &l2);
            SDL_RenderFillRect(renderer_, &r2);
        }
    }
    if (rect.h > 2 * radius) {
        SDL_Rect l = {rect.x, rect.y + radius, t, rect.h - 2 * radius};
        SDL_Rect r = {rect.x + rect.w - t, rect.y + radius, t,
                      rect.h - 2 * radius};
        SDL_RenderFillRect(renderer_, &l);
        SDL_RenderFillRect(renderer_, &r);
    }
}

void Gfx::fill_circle(int cx, int cy, int radius, Color color) {
    if (!renderer_ || radius <= 0) return;
    SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);
    for (int dy = -radius; dy <= radius; ++dy) {
        const int dx = static_cast<int>(std::lround(std::sqrt(
            static_cast<double>(radius) * radius - static_cast<double>(dy) * dy)));
        SDL_Rect row = {cx - dx, cy + dy, 2 * dx + 1, 1};
        SDL_RenderFillRect(renderer_, &row);
    }
}

void Gfx::fill_gradient_v(const SDL_Rect& rect, Color top, Color bottom,
                          int step) {
    if (!renderer_ || rect.h <= 0 || step <= 0) return;
    for (int y = 0; y < rect.h; y += step) {
        const double t = rect.h > 1 ? static_cast<double>(y) / (rect.h - 1) : 0;
        auto mix = [&](Uint8 a, Uint8 b) {
            return static_cast<Uint8>(a + (b - a) * t);
        };
        SDL_SetRenderDrawColor(renderer_, mix(top.r, bottom.r),
                               mix(top.g, bottom.g), mix(top.b, bottom.b),
                               mix(top.a, bottom.a));
        SDL_Rect band = {rect.x, rect.y + y, rect.w,
                         std::min(step, rect.h - y)};
        SDL_RenderFillRect(renderer_, &band);
    }
}

void Gfx::mask_corners(const SDL_Rect& rect, int radius, Color color,
                       bool top, bool bottom) {
    if (!renderer_ || radius <= 0) return;
    radius = std::min(radius, std::min(rect.w, rect.h) / 2);
    SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);
    for (int k = 0; k < radius; ++k) {
        const int inset = corner_inset(radius, k);
        if (inset <= 0) continue;
        if (top) {
            SDL_Rect l = {rect.x, rect.y + k, inset, 1};
            SDL_Rect r = {rect.x + rect.w - inset, rect.y + k, inset, 1};
            SDL_RenderFillRect(renderer_, &l);
            SDL_RenderFillRect(renderer_, &r);
        }
        if (bottom) {
            SDL_Rect l = {rect.x, rect.y + rect.h - 1 - k, inset, 1};
            SDL_Rect r = {rect.x + rect.w - inset, rect.y + rect.h - 1 - k,
                          inset, 1};
            SDL_RenderFillRect(renderer_, &l);
            SDL_RenderFillRect(renderer_, &r);
        }
    }
}

void Gfx::shadow(const SDL_Rect& rect, int radius, int spread, int alpha) {
    // Stacked translucent rounded rects: cheap soft drop shadow.
    constexpr int kLayers = 6;
    for (int i = kLayers; i >= 1; --i) {
        const int grow = spread * i / kLayers;
        SDL_Rect r = {rect.x - grow, rect.y - grow / 2 + spread / 3,
                      rect.w + 2 * grow, rect.h + 2 * grow};
        fill_round(r, radius + grow,
                   Color{0, 0, 0, static_cast<Uint8>(alpha / kLayers)});
    }
}

int Gfx::text_right(const std::string& utf8, int right, int y, FontSize size,
                    Color color) {
    const int w = text_width(utf8, size);
    return text(utf8, right - w, y, size, color);
}

void Gfx::frame(const SDL_Rect& rect, Color color, int thickness) {
    SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);
    for (int i = 0; i < thickness; ++i) {
        SDL_Rect r = {rect.x - i, rect.y - i, rect.w + 2 * i, rect.h + 2 * i};
        SDL_RenderDrawRect(renderer_, &r);
    }
}

int Gfx::text(const std::string& utf8, int x, int y, FontSize size, Color color) {
    if (utf8.empty() || !renderer_) return 0;
    
    std::string cache_key = utf8 + "|" + std::to_string(static_cast<int>(size)) + "|" +
                            std::to_string(color.r) + "," + std::to_string(color.g) + "," +
                            std::to_string(color.b) + "," + std::to_string(color.a);
                            
    SDL_Texture* tex = nullptr;
    auto it = text_cache_.find(cache_key);
    if (it != text_cache_.end()) {
        tex = it->second;
    } else {
        TTF_Font* font = font_body_;
        if (size == FontSize::Small && font_small_) font = font_small_;
        else if (size == FontSize::Title && font_title_) font = font_title_;
        else if (size == FontSize::Huge && font_huge_) font = font_huge_;
        else if (size == FontSize::Note && font_note_) font = font_note_;
        
        if (!font && font_body_) font = font_body_; // fallback
        if (!font) return 0;

        SDL_Color sdl_color = {color.r, color.g, color.b, color.a};
        SDL_Surface* surf = TTF_RenderUTF8_Blended(font, utf8.c_str(), sdl_color);
        if (surf) {
            tex = SDL_CreateTextureFromSurface(renderer_, surf);
            SDL_FreeSurface(surf);
            if (tex) {
                text_cache_[cache_key] = tex;
            }
        }
    }
    
    if (tex) {
        int w = 0, h = 0;
        SDL_QueryTexture(tex, nullptr, nullptr, &w, &h);
        SDL_Rect dst = {x, y, w, h};
        SDL_RenderCopy(renderer_, tex, nullptr, &dst);
        return w;
    }
    return 0;
}

int Gfx::text_centered(const std::string& utf8, int cx, int y, FontSize size, Color color) {
    int w = text_width(utf8, size);
    return text(utf8, cx - w / 2, y, size, color);
}

int Gfx::text_width(const std::string& utf8, FontSize size) {
    TTF_Font* font = font_body_;
    if (size == FontSize::Small && font_small_) font = font_small_;
    else if (size == FontSize::Title && font_title_) font = font_title_;
    else if (size == FontSize::Huge && font_huge_) font = font_huge_;
    else if (size == FontSize::Note && font_note_) font = font_note_;
    
    if (!font && font_body_) font = font_body_; // fallback
    if (!font) return 0;

    int w = 0, h = 0;
    TTF_SizeUTF8(font, utf8.c_str(), &w, &h);
    return w;
}

SDL_Texture* Gfx::texture_from_memory(const void* data, size_t size) {
    if (!data || size == 0) return nullptr;
    SDL_RWops* rw = SDL_RWFromConstMem(data, static_cast<int>(size));
    if (!rw) return nullptr;
    SDL_Surface* surface = IMG_Load_RW(rw, 1);
    if (!surface) return nullptr;
    SDL_Texture* texture = SDL_CreateTextureFromSurface(renderer_, surface);
    SDL_FreeSurface(surface);
    return texture;
}

} // namespace gnx::gfx
