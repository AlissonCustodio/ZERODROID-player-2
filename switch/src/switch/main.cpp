#include <switch.h>
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <future>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <vector>
#include "../core/boosteroid_api.hpp"
#include "../core/http.hpp"
#include "../core/qrcodegen.hpp"
#include "json.hpp"
#include "covers.hpp"
#include "gfx.hpp"
#include "ui.hpp"
#include "stream/engine.hpp"

// Render crisp QR Code via software surface to bypass HW rect limits
void draw_qr_code(SDL_Renderer* renderer, int startX, int startY, int boxSize, const std::string& text) {
    if (text.empty() || !renderer) return;

    static SDL_Texture* cached_qr = nullptr;
    static std::string cached_text = "";

    if (cached_text != text) {
        if (cached_qr) {
            SDL_DestroyTexture(cached_qr);
            cached_qr = nullptr;
        }
        cached_text = text;

        try {
            qrcodegen::QrCode qr = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::LOW);
            int modules = qr.getSize();
            int cellSize = boxSize / (modules + 4);

            SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormat(0, boxSize, boxSize, 32, SDL_PIXELFORMAT_RGBA32);
            if (surf) {
                SDL_FillRect(surf, NULL, SDL_MapRGBA(surf->format, 255, 255, 255, 255));
                int marginX = (boxSize - modules * cellSize) / 2;
                int marginY = (boxSize - modules * cellSize) / 2;
                Uint32 black = SDL_MapRGBA(surf->format, 12, 10, 24, 255);
                
                for (int y = 0; y < modules; ++y) {
                    for (int x = 0; x < modules; ++x) {
                        if (qr.getModule(x, y)) {
                            SDL_Rect r = {marginX + x * cellSize, marginY + y * cellSize, cellSize, cellSize};
                            SDL_FillRect(surf, &r, black);
                        }
                    }
                }
                cached_qr = SDL_CreateTextureFromSurface(renderer, surf);
                SDL_FreeSurface(surf);
            }
        } catch (...) {
        }
    }

    SDL_Rect dst = {startX, startY, boxSize, boxSize};
    if (cached_qr) {
        SDL_RenderCopy(renderer, cached_qr, NULL, &dst);
    } else {
        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
        SDL_RenderFillRect(renderer, &dst);
    }
}

struct AsyncPollResult {
    ZERODROID::DeviceCodePollResult result{ZERODROID::DeviceCodePollResult::Error};
    std::string token;
};

struct AsyncLibraryResult {
    bool profileOk{false};
    bool gamesOk{false};
    ZERODROID::BoosteroidUser user;
    std::vector<ZERODROID::GameItem> games;
    std::string error;
};

struct AsyncServerConfigResult {
    bool ok{false};
    std::vector<ZERODROID::ServerLocation> locations;
    ZERODROID::ServerPreferences preferences;
    std::string error;
};

struct AsyncServerSaveResult {
    bool ok{false};
    std::string error;
};

struct ServerSettings {
    bool allowDistantRegions{true};
    int preferredLocationId{0};
    std::string preferredLocationLabel{"Automatico"};
    bool xboxFaceLayout{false};
    int language{0};  // 0 = Espanol, 1 = English
    std::vector<int> favoriteGameIds;
    std::vector<int> recentGameIds;
};

enum class LibraryTab {
    All = 0,
    Favorites = 1,
    Recent = 2,
};

ServerSettings load_server_settings() {
    ServerSettings settings;
    std::ifstream file("sdmc:/switch/ZERODROID/settings.json");
    if (!file.is_open()) return settings;
    try {
        nlohmann::json value;
        file >> value;
        settings.allowDistantRegions =
            value.value("allowDistantRegions", true);
        settings.preferredLocationId =
            value.value("preferredLocationId", 0);
        settings.preferredLocationLabel = value.value(
            "preferredLocationLabel", std::string("Automatico"));
        settings.xboxFaceLayout = value.value("xboxFaceLayout", false);
        settings.language = std::clamp(value.value("language", 0), 0, 1);
        settings.favoriteGameIds = value.value(
            "favoriteGameIds", std::vector<int>{});
        settings.recentGameIds = value.value(
            "recentGameIds", std::vector<int>{});
    } catch (...) {
    }
    return settings;
}

bool save_server_settings(const ServerSettings& settings) {
    mkdir("sdmc:/switch", 0777);
    mkdir("sdmc:/switch/ZERODROID", 0777);
    std::ofstream file("sdmc:/switch/ZERODROID/settings.json");
    if (!file.is_open()) return false;
    file << nlohmann::json({
        {"version", 4},
        {"allowDistantRegions", settings.allowDistantRegions},
        {"preferredLocationId", settings.preferredLocationId},
        {"preferredLocationLabel", settings.preferredLocationLabel},
        {"xboxFaceLayout", settings.xboxFaceLayout},
        {"language", settings.language},
        {"favoriteGameIds", settings.favoriteGameIds},
        {"recentGameIds", settings.recentGameIds},
    }).dump(2);
    return file.good();
}

bool contains_game_id(const std::vector<int>& values, int gameId) {
    return std::find(values.begin(), values.end(), gameId) != values.end();
}

void toggle_game_id(std::vector<int>& values, int gameId) {
    const auto found = std::find(values.begin(), values.end(), gameId);
    if (found == values.end()) {
        values.push_back(gameId);
    } else {
        values.erase(found);
    }
}

void remember_recent_game(std::vector<int>& values, int gameId) {
    values.erase(std::remove(values.begin(), values.end(), gameId), values.end());
    values.insert(values.begin(), gameId);
    constexpr std::size_t kRecentLimit = 30;
    if (values.size() > kRecentLimit) values.resize(kRecentLimit);
}

std::string lowercase_ascii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char character) {
                       return static_cast<char>(std::tolower(character));
                   });
    return value;
}

std::string open_search_keyboard(const std::string& initial, int language) {
    SwkbdConfig keyboard{};
    char buffer[256]{};
    if (R_FAILED(swkbdCreate(&keyboard, 0))) return initial;
    swkbdConfigMakePresetDefault(&keyboard);
    swkbdConfigSetGuideText(
        &keyboard, language == 1 ? "Search your games" : "Buscar juegos");
    swkbdConfigSetInitialText(&keyboard, initial.c_str());
    const Result result = swkbdShow(&keyboard, buffer, sizeof(buffer));
    swkbdClose(&keyboard);
    return R_SUCCEEDED(result) ? std::string(buffer) : initial;
}

std::string fit_text(
    gnx::gfx::Gfx& gfx,
    const std::string& text,
    int maxWidth,
    gnx::gfx::FontSize size = gnx::gfx::FontSize::Small) {
    if (gfx.text_width(text, size) <= maxWidth) return text;

    std::string shortened = text;
    constexpr const char* suffix = "...";
    while (!shortened.empty() &&
           gfx.text_width(shortened + suffix, size) > maxWidth) {
        std::size_t previous = shortened.size() - 1;
        while (previous > 0 &&
               (static_cast<unsigned char>(shortened[previous]) & 0xc0U) == 0x80U) {
            --previous;
        }
        shortened.erase(previous);
    }
    return shortened + suffix;
}

bool point_in_rect(int x, int y, const gnx::stream::QuickRect& rect) {
    return x >= rect.x && x < rect.x + rect.w &&
           y >= rect.y && y < rect.y + rect.h;
}

// Touch controller for the in-stream two-dot menu. Returns true when the tap
// belongs to the panel. A tap outside closes it and remains available to the
// independent Guide/Home target.
bool handle_stream_settings_touch(gnx::stream::QuickMenuState& state,
                                  int x, int y, bool& layoutChanged) {
    layoutChanged = false;
    if (point_in_rect(x, y, gnx::stream::kQuickToggleRect)) {
        state.open = !state.open;
        return true;
    }
    if (!state.open) return false;
    if (!point_in_rect(x, y, gnx::stream::kQuickPanelRect)) {
        state.open = false;
        return false;
    }

    bool changed = false;
    if (point_in_rect(x, y,
                      gnx::stream::quick_row_rect(
                          gnx::stream::QuickPerformance))) {
        state.performance = !state.performance;
        changed = true;
    } else if (point_in_rect(
                   x, y, gnx::stream::quick_row_rect(
                             gnx::stream::QuickController))) {
        state.xboxFaceLayout = !state.xboxFaceLayout;
        layoutChanged = true;
        changed = true;
    } else if (point_in_rect(x, y, gnx::stream::kQuickResetRect)) {
        state.brightness = 0;
        state.contrast = 100;
        state.saturation = 100;
        state.gamma = 100;
        state.sharpness = 0;
        changed = true;
    } else {
        for (int row = gnx::stream::QuickBrightness;
             row <= gnx::stream::QuickSharpness; ++row) {
            int direction = 0;
            if (point_in_rect(x, y, gnx::stream::quick_minus_rect(row))) {
                direction = -1;
            } else if (point_in_rect(
                           x, y, gnx::stream::quick_plus_rect(row))) {
                direction = 1;
            }
            if (direction == 0) continue;
            if (row == gnx::stream::QuickBrightness) {
                state.brightness += direction * 5;
            } else if (row == gnx::stream::QuickContrast) {
                state.contrast += direction * 10;
            } else if (row == gnx::stream::QuickSaturation) {
                state.saturation += direction * 10;
            } else if (row == gnx::stream::QuickGamma) {
                state.gamma += direction * 5;
            } else {
                state.sharpness = (state.sharpness + direction + 4) % 4;
            }
            changed = true;
            break;
        }
    }
    if (changed) state = gnx::stream::normalized_quick_menu(state);
    return true;
}

void draw_cover_texture(
    SDL_Renderer* renderer,
    SDL_Texture* texture,
    const SDL_Rect& destination) {
    if (!renderer || !texture) return;

    int width = 0;
    int height = 0;
    if (SDL_QueryTexture(texture, nullptr, nullptr, &width, &height) != 0 ||
        width <= 0 || height <= 0) {
        return;
    }

    SDL_Rect source{0, 0, width, height};
    const long long sourceRatio = static_cast<long long>(width) * destination.h;
    const long long targetRatio = static_cast<long long>(height) * destination.w;
    if (sourceRatio > targetRatio) {
        source.w = std::max(1, height * destination.w / destination.h);
        source.x = (width - source.w) / 2;
    } else if (sourceRatio < targetRatio) {
        source.h = std::max(1, width * destination.h / destination.w);
        source.y = (height - source.h) / 2;
    }
    SDL_RenderCopy(renderer, texture, &source, &destination);
}

void initialize_log() {
    mkdir("sdmc:/switch", 0777);
    mkdir("sdmc:/switch/ZERODROID", 0777);
    if (std::freopen("sdmc:/switch/ZERODROID/zerodroid.log", "w", stderr)) {
        setvbuf(stderr, nullptr, _IOLBF, 0);
    }
}

namespace gui = gnx::ui;

// ZERODROID-Switch Main Engine with Direct 2D QR Rendering
int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    initialize_log();
    std::fprintf(stderr, "ZERODROID v%s starting\n", ZERODROID_VERSION);

    // 1. Initialize Nintendo Switch Network Sockets
    const bool socketsReady = R_SUCCEEDED(socketInitializeDefault());
    if (!socketsReady) {
        std::fprintf(stderr, "Socket init failed\n");
    } else {
        std::fprintf(stderr, "Network sockets ready\n");
    }

    // Initialize PL service for shared fonts (REQUIRED for text rendering)
    const bool plReady = R_SUCCEEDED(plInitialize(PlServiceType_User));
    if (!plReady) {
        std::fprintf(stderr, "PL service init failed\n");
    }

    // The QR flow is HTTPS. Switch has no system CA store, so use the bundle
    // shipped in this NRO's romfs.
    const bool romfsReady = R_SUCCEEDED(romfsInit());
    if (romfsReady) {
        gnx::Http::set_ca_bundle("romfs:/cacert.pem");
        std::fprintf(stderr, "romfs and TLS CA bundle ready\n");
    } else {
        std::fprintf(stderr, "romfs init failed; HTTPS will not work\n");
    }

    // 2. Initialize Graphical Subsystem (SDL2 2D Engine)
    gnx::gfx::Gfx gfx;
    if (!gfx.init()) {
        std::fprintf(stderr, "GFX Init failed!\n");
        if (romfsReady) romfsExit();
        if (plReady) plExit();
        if (socketsReady) socketExit();
        return EXIT_FAILURE;
    }
    auto covers = std::make_unique<gnx::Covers>(
        gfx, "sdmc:/switch/ZERODROID/covers");

    // Dois jogadores: "pad" = jogador 1 (No1/portatil), "pad2" = jogador 2 (No2).
    padConfigureInput(2, HidNpadStyleSet_NpadStandard);
    PadState pad;
    PadState pad2;
    padInitializeDefault(&pad);
    padInitialize(&pad2, HidNpadIdType_No2);
    hidInitializeTouchScreen();

    // 3. Initialize ZERODROID Boosteroid Engine
    ZERODROID::BoosteroidAPI api;
    ServerSettings serverSettings = load_server_settings();
    auto ui = [&serverSettings](const char* spanish, const char* english) {
        return serverSettings.language == 1 ? english : spanish;
    };
    gnx::stream::QuickMenuState quickMenuState;
    quickMenuState.xboxFaceLayout = serverSettings.xboxFaceLayout;
    auto stream = std::make_unique<gnx::stream::Engine>(api, gfx.renderer());
    stream->set_xbox_face_layout(serverSettings.xboxFaceLayout);
    stream->set_quick_menu_state(quickMenuState);
    ZERODROID::DeviceCodeAuthArtifact authArtifact;

    bool hasSession = api.loadSessionFromSD();
    std::string loginStatus = ui("Preparando inicio de sesion...",
                                 "Preparing sign in...");
    if (!hasSession) {
        if (api.requestDeviceCode(authArtifact)) {
            loginStatus = ui("Esperando autorizacion desde el movil...",
                             "Waiting for authorization from your phone...");
            std::fprintf(stderr, "QR UUID generated\n");
        } else {
            loginStatus = ui("No se pudo crear el codigo QR.",
                             "Could not create the QR code.");
        }
    }

    using SteadyClock = std::chrono::steady_clock;
    auto qrCreatedAt = SteadyClock::now();
    auto nextPollAt = SteadyClock::now();
    std::future<AsyncPollResult> pollFuture;
    bool pollInFlight = false;

    std::future<AsyncLibraryResult> libraryFuture;
    bool libraryInFlight = false;
    bool libraryReady = false;
    bool libraryOk = false;
    ZERODROID::BoosteroidUser libraryUser;
    std::vector<ZERODROID::GameItem> libraryGames;
    std::vector<std::size_t> visibleGames;
    std::string libraryError;
    std::string libraryNotice;
    std::string searchQuery;
    LibraryTab libraryTab = LibraryTab::All;
    std::size_t selectedGame = 0;
    bool settingsOpen = false;
    bool serverConfigReady = false;
    bool serverConfigInFlight = false;
    std::future<AsyncServerConfigResult> serverConfigFuture;
    std::vector<ZERODROID::ServerLocation> serverLocations;
    std::string serverConfigError;
    std::size_t selectedLocation = 0;  // 0 = automatic
    int selectedSettingsRow = 0;       // regions, controller, location, language, logout
    bool serverSaveInFlight = false;
    std::future<AsyncServerSaveResult> serverSaveFuture;
    bool launchPanel = false;
    bool dekoStreaming = false;
    bool touchWasDown = false;
    int touchDownX = 0;
    int touchDownY = 0;
    int touchLastX = 0;
    int touchLastY = 0;
    uint64_t guideTouchUntil = 0;
    std::string launchingTitle;
    int launchingGameId = 0;

    auto rebuildVisibleGames = [&]() {
        visibleGames.clear();
        const std::string normalizedQuery = lowercase_ascii(searchQuery);
        const auto matchesSearch = [&](const ZERODROID::GameItem& game) {
            return normalizedQuery.empty() ||
                   lowercase_ascii(game.title).find(normalizedQuery) !=
                       std::string::npos;
        };
        if (libraryTab == LibraryTab::Recent) {
            for (int gameId : serverSettings.recentGameIds) {
                const auto found = std::find_if(
                    libraryGames.begin(), libraryGames.end(),
                    [gameId](const ZERODROID::GameItem& game) {
                        return game.id == gameId;
                    });
                if (found != libraryGames.end() && matchesSearch(*found)) {
                    visibleGames.push_back(static_cast<std::size_t>(
                        std::distance(libraryGames.begin(), found)));
                }
            }
        } else {
            for (std::size_t index = 0; index < libraryGames.size(); ++index) {
                const auto& game = libraryGames[index];
                if (libraryTab == LibraryTab::Favorites &&
                    !contains_game_id(serverSettings.favoriteGameIds, game.id)) {
                    continue;
                }
                if (matchesSearch(game)) visibleGames.push_back(index);
            }
        }
        selectedGame = visibleGames.empty()
            ? 0
            : std::min(selectedGame, visibleGames.size() - 1);
    };

    auto startServerConfigLoad = [&]() {
        if (!hasSession || serverConfigInFlight || serverSaveInFlight) return;
        serverConfigInFlight = true;
        serverConfigReady = false;
        serverConfigError.clear();
        serverConfigFuture = std::async(std::launch::async, [&api]() {
            AsyncServerConfigResult result;
            result.ok = api.getServerConfiguration(
                result.locations, result.preferences);
            if (!result.ok) result.error = api.lastError();
            return result;
        });
    };

    auto startServerSave = [&]() {
        if (!serverConfigReady || serverConfigInFlight || serverSaveInFlight) {
            return;
        }
        const ZERODROID::ServerPreferences preferences{
            serverSettings.allowDistantRegions,
            serverSettings.preferredLocationId};
        serverSaveInFlight = true;
        serverConfigError.clear();
        serverSaveFuture = std::async(
            std::launch::async, [&api, preferences]() {
                AsyncServerSaveResult result;
                result.ok = api.updateServerConfiguration(preferences);
                if (!result.ok) result.error = api.lastError();
                return result;
            });
    };

    auto startLibraryLoad = [&]() {
        if (!hasSession || libraryInFlight) return;
        libraryInFlight = true;
        libraryReady = false;
        libraryOk = false;
        libraryError.clear();
        libraryNotice.clear();
        std::fprintf(stderr, "Starting Boosteroid library load\n");
        libraryFuture = std::async(std::launch::async, [&api]() {
            AsyncLibraryResult result;
            result.profileOk = api.getUserProfile(result.user);
            const std::string profileError = api.lastError();
            result.gamesOk = api.getInstalledGames(result.games);
            if (!result.gamesOk) result.error = api.lastError();
            if (result.error.empty() && !result.profileOk) result.error = profileError;
            return result;
        });
    };

    auto createNewQr = [&]() {
        if (pollInFlight) return;
        if (api.requestDeviceCode(authArtifact)) {
            qrCreatedAt = SteadyClock::now();
            nextPollAt = qrCreatedAt;
            loginStatus = ui("Esperando autorizacion desde el movil...",
                             "Waiting for authorization from your phone...");
            std::fprintf(stderr, "New QR UUID generated\n");
        } else {
            loginStatus = ui("No se pudo crear el codigo QR.",
                             "Could not create the QR code.");
        }
    };

    auto logout = [&]() {
        if (libraryInFlight || serverConfigInFlight || serverSaveInFlight) {
            libraryNotice = ui(
                "Espera a que terminen las consultas para cerrar la sesion.",
                "Wait for the pending requests before signing out.");
            return false;
        }
        api.logout();
        hasSession = false;
        libraryReady = false;
        libraryOk = false;
        libraryGames.clear();
        visibleGames.clear();
        libraryUser = ZERODROID::BoosteroidUser();
        libraryError.clear();
        libraryNotice.clear();
        searchQuery.clear();
        libraryTab = LibraryTab::All;
        selectedGame = 0;
        settingsOpen = false;
        covers->drop_textures();
        createNewQr();
        return true;
    };

    if (hasSession) startLibraryLoad();

    // 4. Main SDL2 Graphical Render Loop
    while (appletMainLoop()) {
        padUpdate(&pad);
        padUpdate(&pad2);
        u64 kDown = padGetButtonsDown(&pad);
        const u64 kHeld = padGetButtons(&pad);

        if (dekoStreaming) {
            HidTouchScreenState touchState{};
            const bool touching =
                hidGetTouchScreenStates(&touchState, 1) > 0 &&
                touchState.count > 0;
            if (touching) {
                const int x = touchState.touches[0].x * gnx::gfx::kWidth / 1280;
                const int y = touchState.touches[0].y * gnx::gfx::kHeight / 720;
                if (!touchWasDown) {
                    touchDownX = x;
                    touchDownY = y;
                }
                touchWasDown = true;
                touchLastX = x;
                touchLastY = y;
            } else if (touchWasDown) {
                touchWasDown = false;
                const int dx = std::abs(touchLastX - touchDownX);
                const int dy = std::abs(touchLastY - touchDownY);
                if (dx < 100 && dy < 100) {
                    const bool wasOpen = quickMenuState.open;
                    bool layoutChanged = false;
                    const bool quickTouch = handle_stream_settings_touch(
                        quickMenuState, touchLastX, touchLastY, layoutChanged);
                    if (quickTouch || wasOpen != quickMenuState.open) {
                        stream->set_quick_menu_state(quickMenuState);
                    }
                    if (layoutChanged) {
                        serverSettings.xboxFaceLayout =
                            quickMenuState.xboxFaceLayout;
                        stream->set_xbox_face_layout(
                            serverSettings.xboxFaceLayout);
                        save_server_settings(serverSettings);
                    }
                    if (!quickTouch && point_in_rect(
                            touchLastX, touchLastY,
                            gnx::stream::kGuideButtonRect)) {
                        guideTouchUntil = SDL_GetTicks64() + 160;
                    }
                }
            }

            const bool guidePressed = SDL_GetTicks64() < guideTouchUntil;
            stream->set_guide_button_pressed(guidePressed);
            const u64 exitMask =
                HidNpadButton_L | HidNpadButton_R | HidNpadButton_Minus;
            const bool leaveStream = (kHeld & exitMask) == exitMask;
            stream->send_gamepad(
                0, padGetStickPos(&pad, 0), padGetStickPos(&pad, 1), kHeld);
            const bool secondPadConnected = padIsConnected(&pad2);
            stream->set_player_connected(1, secondPadConnected);
            if (secondPadConnected) {
                stream->send_gamepad(
                    1, padGetStickPos(&pad2, 0), padGetStickPos(&pad2, 1),
                    padGetButtons(&pad2));
            }
            stream->pump_video();

            const auto streamState = stream->state();
            if (leaveStream || streamState == gnx::stream::EngineState::Failed ||
                streamState == gnx::stream::EngineState::Stopped) {
                const std::string streamError = stream->error();
                stream->end_deko_output();
                stream->stop();
                dekoStreaming = false;
                touchWasDown = false;
                guideTouchUntil = 0;
                quickMenuState.open = false;
                if (!gfx.resume()) break;
                stream = std::make_unique<gnx::stream::Engine>(api, gfx.renderer());
                stream->set_xbox_face_layout(serverSettings.xboxFaceLayout);
                stream->set_quick_menu_state(quickMenuState);
                covers = std::make_unique<gnx::Covers>(
                    gfx, "sdmc:/switch/ZERODROID/covers");
                libraryNotice = streamError.empty()
                    ? "Streaming cerrado."
                    : "Streaming termino: " + streamError;
            }
            continue;
        }

        if (kDown & HidNpadButton_Plus) {
            break; // Exit app cleanly
        }

        const auto now = SteadyClock::now();

        if (serverConfigInFlight &&
            serverConfigFuture.wait_for(std::chrono::milliseconds(0)) ==
                std::future_status::ready) {
            try {
                AsyncServerConfigResult completed = serverConfigFuture.get();
                serverLocations = std::move(completed.locations);
                serverConfigError = std::move(completed.error);
                serverConfigReady = completed.ok;
                selectedLocation = 0;
                if (completed.ok) {
                    serverSettings.allowDistantRegions =
                        completed.preferences.allowDistantRegions;
                    serverSettings.preferredLocationId =
                        completed.preferences.preferredLocationId;
                    serverSettings.preferredLocationLabel = "Automatico";
                    for (std::size_t i = 0; i < serverLocations.size(); ++i) {
                        if (serverLocations[i].id ==
                            serverSettings.preferredLocationId) {
                            selectedLocation = i + 1;
                            serverSettings.preferredLocationLabel =
                                serverLocations[i].title;
                            break;
                        }
                    }
                    save_server_settings(serverSettings);
                }
            } catch (const std::exception& error) {
                serverConfigReady = false;
                serverConfigError = error.what();
            }
            serverConfigInFlight = false;
        }

        if (serverSaveInFlight &&
            serverSaveFuture.wait_for(std::chrono::milliseconds(0)) ==
                std::future_status::ready) {
            try {
                AsyncServerSaveResult completed = serverSaveFuture.get();
                if (completed.ok) {
                    save_server_settings(serverSettings);
                    libraryNotice = "Configuracion de servidor guardada en Boosteroid.";
                    serverConfigError.clear();
                } else {
                    serverConfigError = completed.error;
                    libraryNotice = "No se pudo guardar: " + completed.error;
                }
            } catch (const std::exception& error) {
                serverConfigError = error.what();
            }
            serverSaveInFlight = false;
        }

        if (launchPanel &&
            stream->state() == gnx::stream::EngineState::Streaming) {
            if (launchingGameId != 0) {
                remember_recent_game(serverSettings.recentGameIds,
                                     launchingGameId);
                save_server_settings(serverSettings);
                rebuildVisibleGames();
                launchingGameId = 0;
            }
            covers->drop_textures();
            gfx.suspend();
            if (!stream->begin_deko_output()) {
                stream->stop();
                if (!gfx.resume()) break;
                stream = std::make_unique<gnx::stream::Engine>(api, gfx.renderer());
                stream->set_xbox_face_layout(serverSettings.xboxFaceLayout);
                stream->set_quick_menu_state(quickMenuState);
                covers = std::make_unique<gnx::Covers>(
                    gfx, "sdmc:/switch/ZERODROID/covers");
                libraryNotice = "No se pudo iniciar la salida de video de Switch.";
                launchPanel = false;
            } else {
                launchPanel = false;
                dekoStreaming = true;
                continue;
            }
        }
        if (!hasSession && pollInFlight &&
            pollFuture.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
            const AsyncPollResult completed = pollFuture.get();
            pollInFlight = false;
            switch (completed.result) {
                case ZERODROID::DeviceCodePollResult::Succeeded:
                    hasSession = true;
                    loginStatus = ui("Sesion vinculada correctamente.",
                                     "Account linked successfully.");
                    std::fprintf(stderr, "QR login succeeded and session was saved\n");
                    startLibraryLoad();
                    break;
                case ZERODROID::DeviceCodePollResult::Expired:
                    std::fprintf(stderr, "QR expired; generating a replacement\n");
                    createNewQr();
                    break;
                case ZERODROID::DeviceCodePollResult::Error:
                    loginStatus = ui("Error de red. Reintentando...",
                                     "Network error. Retrying...");
                    std::fprintf(stderr, "QR poll error: %s\n", api.lastError().c_str());
                    nextPollAt = now + std::chrono::seconds(authArtifact.intervalSeconds);
                    break;
                case ZERODROID::DeviceCodePollResult::Pending:
                    loginStatus = ui(
                        "Esperando autorizacion desde el movil...",
                        "Waiting for authorization from your phone...");
                    nextPollAt = now + std::chrono::seconds(authArtifact.intervalSeconds);
                    break;
            }
        }

        if (!hasSession && !pollInFlight && !authArtifact.deviceCode.empty() && now >= nextPollAt) {
            const std::string code = authArtifact.deviceCode;
            pollFuture = std::async(std::launch::async, [&api, code]() {
                AsyncPollResult result;
                result.result = api.pollDeviceCodeStatus(code, result.token);
                return result;
            });
            pollInFlight = true;
        }

        if (!hasSession && !pollInFlight &&
            now - qrCreatedAt >= std::chrono::seconds(authArtifact.expiresInSeconds)) {
            createNewQr();
        }

        if (hasSession && libraryInFlight &&
            libraryFuture.wait_for(std::chrono::milliseconds(0)) ==
                std::future_status::ready) {
            try {
                AsyncLibraryResult completed = libraryFuture.get();
                libraryGames = std::move(completed.games);
                libraryUser = std::move(completed.user);
                libraryOk = completed.gamesOk;
                libraryError = std::move(completed.error);
                if (!libraryOk && libraryError.empty()) {
                    libraryError = ui(
                        "No se pudo cargar la biblioteca de Boosteroid.",
                        "Could not load the Boosteroid library.");
                }
                selectedGame = 0;
                rebuildVisibleGames();
                std::fprintf(stderr, "Library load finished: ok=%d games=%zu error=%s\n",
                             libraryOk ? 1 : 0, libraryGames.size(),
                             libraryError.c_str());
            } catch (const std::exception& error) {
                libraryOk = false;
                libraryError = error.what();
                std::fprintf(stderr, "Library worker exception: %s\n", error.what());
            } catch (...) {
                libraryOk = false;
                libraryError = ui(
                    "Fallo desconocido al cargar la biblioteca.",
                    "Unknown error while loading the library.");
                std::fprintf(stderr, "Unknown library worker exception\n");
            }
            libraryInFlight = false;
            libraryReady = true;
        }

        if (!hasSession && (kDown & HidNpadButton_Y)) {
            createNewQr();
        }

        if (hasSession && !settingsOpen && !launchPanel &&
            libraryReady && !libraryOk && !libraryInFlight &&
            (kDown & HidNpadButton_Y)) {
            startLibraryLoad();
        }

        if (launchPanel && (kDown & HidNpadButton_B)) {
            const std::string reason = stream->error();
            stream->stop();
            launchPanel = false;
            launchingGameId = 0;
            libraryNotice = reason.empty()
                ? "Inicio cancelado."
                : "No se pudo iniciar: " + reason;
        }

        if (settingsOpen) {
            const std::size_t locationCount = serverLocations.size() + 1;
            if (kDown & HidNpadButton_Up) {
                selectedSettingsRow = std::max(0, selectedSettingsRow - 1);
            }
            if (kDown & HidNpadButton_Down) {
                selectedSettingsRow = std::min(4, selectedSettingsRow + 1);
            }
            if (selectedSettingsRow == 0 && serverConfigReady &&
                (kDown & (HidNpadButton_Left | HidNpadButton_Right |
                          HidNpadButton_A))) {
                serverSettings.allowDistantRegions =
                    !serverSettings.allowDistantRegions;
                save_server_settings(serverSettings);
                startServerSave();
            }
            if (selectedSettingsRow == 1 &&
                (kDown & (HidNpadButton_Left | HidNpadButton_Right |
                          HidNpadButton_A))) {
                serverSettings.xboxFaceLayout =
                    !serverSettings.xboxFaceLayout;
                quickMenuState.xboxFaceLayout =
                    serverSettings.xboxFaceLayout;
                stream->set_xbox_face_layout(serverSettings.xboxFaceLayout);
                stream->set_quick_menu_state(quickMenuState);
                save_server_settings(serverSettings);
                libraryNotice = serverSettings.xboxFaceLayout
                    ? ui("Controles configurados con disposicion fisica Xbox.",
                         "Controls now use the physical Xbox layout.")
                    : ui("Controles configurados con etiquetas Nintendo.",
                         "Controls now use Nintendo button labels.");
            }
            if (selectedSettingsRow == 2 && locationCount > 0) {
                if ((kDown & HidNpadButton_Left) && selectedLocation > 0) {
                    --selectedLocation;
                }
                if ((kDown & HidNpadButton_Right) &&
                    selectedLocation + 1 < locationCount) {
                    ++selectedLocation;
                }
            }
            if ((kDown & HidNpadButton_Y) && !serverConfigInFlight &&
                !serverSaveInFlight) startServerConfigLoad();
            if (selectedSettingsRow == 2 &&
                (kDown & HidNpadButton_A) && serverConfigReady &&
                !serverConfigInFlight && !serverSaveInFlight) {
                serverSettings.preferredLocationId = selectedLocation == 0
                    ? 0 : serverLocations[selectedLocation - 1].id;
                serverSettings.preferredLocationLabel = selectedLocation == 0
                    ? "Automatico"
                    : serverLocations[selectedLocation - 1].title;
                save_server_settings(serverSettings);
                startServerSave();
            }
            if (selectedSettingsRow == 3 &&
                (kDown & (HidNpadButton_Left | HidNpadButton_Right |
                          HidNpadButton_A))) {
                serverSettings.language = serverSettings.language == 0 ? 1 : 0;
                save_server_settings(serverSettings);
                libraryNotice = ui("Idioma cambiado a Espanol.",
                                   "Language changed to English.");
            }
            if (selectedSettingsRow == 4 && (kDown & HidNpadButton_A)) {
                logout();
            }
            if (kDown & HidNpadButton_B) settingsOpen = false;
        } else if (!launchPanel && hasSession && libraryReady &&
                   (kDown & HidNpadButton_Minus)) {
            settingsOpen = true;
            selectedSettingsRow = 0;
            if (!serverConfigReady && !serverConfigInFlight) {
                startServerConfigLoad();
            }
        }

        if (!settingsOpen && !launchPanel && hasSession && libraryReady &&
            libraryOk) {
            constexpr std::size_t kColumns = 5;
            constexpr std::size_t kPageSize = 10;
            if (kDown & HidNpadButton_ZL) {
                const int tab = static_cast<int>(libraryTab);
                libraryTab = static_cast<LibraryTab>((tab + 2) % 3);
                selectedGame = 0;
                rebuildVisibleGames();
            }
            if (kDown & HidNpadButton_ZR) {
                const int tab = static_cast<int>(libraryTab);
                libraryTab = static_cast<LibraryTab>((tab + 1) % 3);
                selectedGame = 0;
                rebuildVisibleGames();
            }
            if (kDown & HidNpadButton_Y) {
                searchQuery = open_search_keyboard(
                    searchQuery, serverSettings.language);
                selectedGame = 0;
                rebuildVisibleGames();
            }
            if (kDown & HidNpadButton_StickR) {
                startLibraryLoad();
            }
            if (!visibleGames.empty() && (kDown & HidNpadButton_X)) {
                const auto& game = libraryGames[visibleGames[selectedGame]];
                const bool wasFavorite = contains_game_id(
                    serverSettings.favoriteGameIds, game.id);
                toggle_game_id(serverSettings.favoriteGameIds, game.id);
                save_server_settings(serverSettings);
                libraryNotice = wasFavorite
                    ? ui("Quitado de Favoritos.", "Removed from Favorites.")
                    : ui("Agregado a Favoritos.", "Added to Favorites.");
                rebuildVisibleGames();
            }
            if (!visibleGames.empty() &&
                (kDown & HidNpadButton_Left) && selectedGame % kColumns > 0) {
                --selectedGame;
            }
            if (!visibleGames.empty() && (kDown & HidNpadButton_Right) &&
                selectedGame + 1 < visibleGames.size() &&
                selectedGame % kColumns + 1 < kColumns) {
                ++selectedGame;
            }
            if (!visibleGames.empty() &&
                (kDown & HidNpadButton_Up) && selectedGame >= kColumns) {
                selectedGame -= kColumns;
            }
            if (!visibleGames.empty() && (kDown & HidNpadButton_Down) &&
                selectedGame + kColumns < visibleGames.size()) {
                selectedGame += kColumns;
            }
            if (!visibleGames.empty() &&
                (kDown & HidNpadButton_L) && selectedGame >= kPageSize) {
                selectedGame -= kPageSize;
            }
            if (!visibleGames.empty() && (kDown & HidNpadButton_R) &&
                selectedGame + kPageSize < visibleGames.size()) {
                selectedGame += kPageSize;
            }
            if (!visibleGames.empty() && (kDown & HidNpadButton_A)) {
                const ZERODROID::GameItem& game =
                    libraryGames[visibleGames[selectedGame]];
                launchingTitle = game.title;
                launchingGameId = game.id;
                libraryNotice.clear();
                launchPanel = true;
                quickMenuState.open = false;
                quickMenuState.xboxFaceLayout =
                    serverSettings.xboxFaceLayout;
                stream->set_xbox_face_layout(serverSettings.xboxFaceLayout);
                stream->set_quick_menu_state(quickMenuState);
                stream->start(game.id);
            }
        }

        covers->pump();

        // Begin Graphical Frame
        gfx.begin_frame();
        const Uint32 ticks = SDL_GetTicks();
        gui::draw_background(gfx);
        gui::draw_brand_bar(gfx, ZERODROID_VERSION);

        // Centered message card used by the loading / error / empty screens.
        const auto drawMessageCard = [&](const std::string& title,
                                         const std::string& line1,
                                         const std::string& line2,
                                         const std::string& line3,
                                         bool error, bool busy) {
            const SDL_Rect card = {360, 250, 1200, 560};
            gui::draw_panel(gfx, card, 32);
            const int cx = card.x + card.w / 2;
            if (busy) {
                gui::draw_spinner(gfx, cx, card.y + 120, 44, ticks);
            } else {
                gfx.fill_circle(cx, card.y + 120, 46,
                                error ? gui::with_alpha(gui::kError, 60)
                                      : gui::with_alpha(gui::kAccent, 60));
                gfx.text_centered(error ? "!" : "i", cx, card.y + 90,
                                  gnx::gfx::FontSize::Title,
                                  error ? gui::kError : gui::kAccentHi);
            }
            gfx.text_centered(gui::fit(gfx, title, card.w - 80,
                                       gnx::gfx::FontSize::Title),
                              cx, card.y + 200, gnx::gfx::FontSize::Title,
                              error ? gui::kError : gui::kText);
            gfx.text_centered(gui::fit(gfx, line1, card.w - 100,
                                       gnx::gfx::FontSize::Body),
                              cx, card.y + 300, gnx::gfx::FontSize::Body,
                              gui::kText);
            gfx.text_centered(gui::fit(gfx, line2, card.w - 100),
                              cx, card.y + 370, gnx::gfx::FontSize::Small,
                              gui::kTextDim);
            if (!line3.empty()) {
                gfx.text_centered(gui::fit(gfx, line3, card.w - 100),
                                  cx, card.y + 430, gnx::gfx::FontSize::Small,
                                  gui::kWarn);
            }
        };

        std::vector<gui::Hint> hints;
        std::string footerRight;

        if (!hasSession) {
            // QR link screen
            const SDL_Rect card = {200, 150, 1520, 790};
            gui::draw_panel(gfx, card, 34);
            gfx.text(ui("Vincula tu cuenta", "Link your account"), 270, 200,
                     gnx::gfx::FontSize::Title, gui::kText);

            const std::string steps[3] = {
                ui("Escanea el QR con tu movil", "Scan the QR with your phone"),
                ui("Inicia sesion en Boosteroid", "Sign in to Boosteroid"),
                ui("Confirma la vinculacion", "Confirm the connection"),
            };
            for (int i = 0; i < 3; ++i) {
                const int y = 330 + i * 110;
                gfx.fill_circle(300, y + 24, 30, gui::kAccent);
                gfx.text_centered(std::to_string(i + 1), 300, y + 4,
                                  gnx::gfx::FontSize::Body,
                                  gnx::gfx::Color{22, 12, 4});
                gfx.text(gui::fit(gfx, steps[i], 650,
                                  gnx::gfx::FontSize::Body),
                         360, y + 6, gnx::gfx::FontSize::Body, gui::kText);
            }

            if (!loginStatus.empty()) {
                const SDL_Rect statusPill = {270, 690, 740, 60};
                gfx.fill_round(statusPill, 30,
                               gui::with_alpha(gui::kWarn, 28));
                gfx.text(gui::fit(gfx, loginStatus, statusPill.w - 50),
                         statusPill.x + 26, statusPill.y + 14,
                         gnx::gfx::FontSize::Small, gui::kWarn);
            }
            const int bx = 270;
            const int bw = gui::draw_badge(gfx, bx, 790, "Y", 44);
            gfx.text(ui("Renovar QR ahora (se renueva solo)",
                        "Refresh QR now (it also refreshes itself)"),
                     bx + bw + 14, 797, gnx::gfx::FontSize::Small,
                     gui::kTextDim);

            const SDL_Rect plate = {1090, 230, 560, 560};
            gfx.shadow(plate, 30, 22, 120);
            gfx.fill_round(plate, 30, gnx::gfx::Color{255, 255, 255, 255});
            draw_qr_code(gfx.renderer(), plate.x + 40, plate.y + 40, 480,
                         authArtifact.qrUrl);
            gfx.text_centered(ui("Boosteroid > Dispositivos", "Boosteroid > Devices"),
                              plate.x + plate.w / 2, plate.y + plate.h + 20,
                              gnx::gfx::FontSize::Small, gui::kFaint);

            hints = {{"Y", ui("Renovar QR", "Refresh QR")},
                     {"+", ui("Salir al menu", "Exit to HOME")}};
        } else if (settingsOpen) {
            const SDL_Rect panel = {160, 124, 1600, 800};
            gui::draw_panel(gfx, panel, 34);
            gfx.text(ui("AJUSTES DE SWITCH BOOSTEROID", "SWITCH BOOSTEROID SETTINGS"),
                     220, 148, gnx::gfx::FontSize::Title, gui::kText);

            const int rowX = 200;
            const int rowW = 1520;
            const int rightEdge = rowX + rowW - 40;

            const SDL_Rect distantRow = {rowX, 232, rowW, 100};
            gui::draw_row(gfx, distantRow, selectedSettingsRow == 0);
            gfx.text(ui("Permitir conexion a regiones lejanas",
                        "Allow connections to distant regions"),
                     distantRow.x + 36, distantRow.y + 14,
                     gnx::gfx::FontSize::Body, gui::kText);
            gfx.text(ui("Ofrece mas maquinas, con posible aumento de latencia.",
                        "Finds more machines, potentially with higher latency."),
                     distantRow.x + 36, distantRow.y + 58,
                     gnx::gfx::FontSize::Small, gui::kTextDim);
            gui::draw_toggle(gfx, rightEdge - 96, distantRow.y + 26,
                             serverSettings.allowDistantRegions);

            const SDL_Rect controllerRow = {rowX, 346, rowW, 100};
            gui::draw_row(gfx, controllerRow, selectedSettingsRow == 1);
            gfx.text(ui("Disposicion de botones A / B / X / Y",
                        "A / B / X / Y button layout"),
                     controllerRow.x + 36, controllerRow.y + 14,
                     gnx::gfx::FontSize::Body, gui::kText);
            gfx.text(serverSettings.xboxFaceLayout
                         ? ui("Xbox: coincide con la posicion fisica del mando Xbox.",
                              "Xbox: matches the physical Xbox controller layout.")
                         : ui("Nintendo: conserva las letras impresas en la Switch.",
                              "Nintendo: keeps the letters printed on the Switch."),
                     controllerRow.x + 36, controllerRow.y + 58,
                     gnx::gfx::FontSize::Small, gui::kTextDim);
            gui::draw_chip(gfx,
                           {rightEdge - 260, controllerRow.y + 24, 260, 52},
                           serverSettings.xboxFaceLayout ? "XBOX" : "NINTENDO",
                           true);

            const SDL_Rect locationRow = {rowX, 460, rowW, 170};
            gui::draw_row(gfx, locationRow, selectedSettingsRow == 2);
            gfx.text(ui("Ubicacion de servidor preferida",
                        "Preferred server location"),
                     locationRow.x + 36, locationRow.y + 14,
                     gnx::gfx::FontSize::Body, gui::kText);
            gfx.text(ui("Se aplicara en el proximo inicio del juego.",
                        "Applies the next time a game starts."),
                     locationRow.x + 36, locationRow.y + 58,
                     gnx::gfx::FontSize::Small, gui::kTextDim);
            {
                const int yw = gui::badge_width(gfx, "Y", 40);
                const int labelW = gfx.text_width(ui("ACTUALIZAR", "REFRESH"),
                                                  gnx::gfx::FontSize::Small);
                const int startX = rightEdge - (yw + 12 + labelW);
                gui::draw_badge(gfx, startX, locationRow.y + 14, "Y", 40);
                gfx.text(ui("ACTUALIZAR", "REFRESH"), startX + yw + 12,
                         locationRow.y + 19, gnx::gfx::FontSize::Small,
                         gui::kTextDim);
            }

            const SDL_Rect locationSelect = {locationRow.x + 36,
                                             locationRow.y + 98, 760, 56};
            gfx.fill_round(locationSelect, 28, gnx::gfx::Color{12, 16, 28, 255});
            gfx.stroke_round(locationSelect, 28, 1, gui::kPanelLine);
            std::string locationLabel = ui("Automatico (recomendado)",
                                           "Automatic (recommended)");
            if (selectedLocation > 0 &&
                selectedLocation <= serverLocations.size()) {
                const auto& location = serverLocations[selectedLocation - 1];
                locationLabel = location.title;
                if (!location.country.empty()) {
                    locationLabel += " (" + location.country + ")";
                }
            }
            gfx.text("<", locationSelect.x + 28, locationSelect.y + 8,
                     gnx::gfx::FontSize::Body, gui::kAccent);
            gfx.text_centered(gui::fit(gfx, locationLabel, 580,
                                       gnx::gfx::FontSize::Body),
                              locationSelect.x + locationSelect.w / 2,
                              locationSelect.y + 8,
                              gnx::gfx::FontSize::Body, gui::kText);
            gfx.text(">", locationSelect.x + locationSelect.w - 52,
                     locationSelect.y + 8, gnx::gfx::FontSize::Body,
                     gui::kAccent);

            const SDL_Rect languageRow = {rowX, 644, rowW, 100};
            gui::draw_row(gfx, languageRow, selectedSettingsRow == 3);
            gfx.text(ui("Idioma de la interfaz", "Interface language"),
                     languageRow.x + 36, languageRow.y + 14,
                     gnx::gfx::FontSize::Body, gui::kText);
            gfx.text(ui("Cambia inmediatamente y se guarda para el proximo inicio.",
                        "Changes immediately and is saved for the next launch."),
                     languageRow.x + 36, languageRow.y + 58,
                     gnx::gfx::FontSize::Small, gui::kTextDim);
            gui::draw_chip(gfx,
                           {rightEdge - 260, languageRow.y + 24, 260, 52},
                           serverSettings.language == 1 ? "ENGLISH" : "ESPANOL",
                           true);

            const SDL_Rect logoutRow = {rowX, 758, rowW, 90};
            gui::draw_row(gfx, logoutRow, selectedSettingsRow == 4,
                          gui::kError,
                          selectedSettingsRow == 4 ? gui::kErrorDeep
                                                   : gnx::gfx::Color{0, 0, 0, 0});
            gfx.text(ui("Cerrar sesion", "Sign out"), logoutRow.x + 36,
                     logoutRow.y + 10, gnx::gfx::FontSize::Body, gui::kText);
            gfx.text(ui("Tus favoritos y recientes permanecen guardados en la consola.",
                        "Favorites and recent games remain saved on this console."),
                     logoutRow.x + 36, logoutRow.y + 52,
                     gnx::gfx::FontSize::Small, gui::kTextDim);
            gui::draw_badge(gfx, rightEdge - 44, logoutRow.y + 23, "A", 44,
                            gui::with_alpha(gui::kError, 70), gui::kText);

            if (serverConfigInFlight) {
                gfx.text(ui("Cargando ubicaciones oficiales de Boosteroid...",
                            "Loading official Boosteroid locations..."),
                         220, 868, gnx::gfx::FontSize::Small, gui::kWarn);
            } else if (serverSaveInFlight) {
                gfx.text(ui("Guardando en tu cuenta de Boosteroid...",
                            "Saving to your Boosteroid account..."),
                         220, 868, gnx::gfx::FontSize::Small, gui::kWarn);
            } else if (!serverConfigError.empty()) {
                gfx.text(gui::fit(gfx, serverConfigError, 1450), 220, 868,
                         gnx::gfx::FontSize::Small, gui::kError);
            }

            hints = {{"D-PAD", ui("Opcion / cambiar", "Option / change")},
                     {"A", ui("Elegir", "Select")},
                     {"B", ui("Volver", "Back")}};
        } else if (launchPanel) {
            const bool failed =
                stream->state() == gnx::stream::EngineState::Failed;
            const SDL_Rect panel = {330, 190, 1260, 700};
            gui::draw_panel(gfx, panel, 36,
                            gui::kPanel,
                            failed ? gui::kError : gui::kPanelLine);
            gfx.text(failed ? ui("No se pudo iniciar el juego",
                                 "Could not start the game")
                            : ui("Iniciando streaming", "Starting stream"),
                     400, 240, gnx::gfx::FontSize::Title,
                     failed ? gui::kError : gui::kText);
            if (failed) {
                gfx.fill_circle(1470, 275, 44, gui::with_alpha(gui::kError, 70));
                gfx.text_centered("!", 1470, 245, gnx::gfx::FontSize::Title,
                                  gui::kError);
            } else {
                gui::draw_spinner(gfx, 1470, 275, 40, ticks);
            }
            gfx.text(gui::fit(gfx, launchingTitle, 1000,
                              gnx::gfx::FontSize::Body),
                     400, 350, gnx::gfx::FontSize::Body, gui::kAccentHi);
            const std::string streamStatus = failed ? stream->error()
                                                    : stream->status();
            gfx.text(gui::fit(gfx, streamStatus, 1120,
                              gnx::gfx::FontSize::Body),
                     400, 420, gnx::gfx::FontSize::Body,
                     failed ? gui::kError : gui::kWarn);
            if (!failed) {
                gui::draw_progress_sweep(gfx, {400, 500, 1120, 10}, ticks);
            }
            const std::string route = std::string(ui("Servidor: ", "Server: ")) +
                serverSettings.preferredLocationLabel +
                (serverSettings.allowDistantRegions
                    ? ui(" | regiones lejanas permitidas",
                         " | distant regions allowed")
                    : ui(" | solo mi region", " | my region only"));
            gfx.text(gui::fit(gfx, route, 1120), 400, 560,
                     gnx::gfx::FontSize::Small, gui::kTextDim);
            gfx.text(ui("La asignacion de una maquina puede tardar varios minutos.",
                        "Machine assignment may take several minutes."),
                     400, 610, gnx::gfx::FontSize::Small, gui::kTextDim);
            gui::draw_button(gfx, {400, 724, 470, 80},
                             ui("Cancelar", "Cancel"), "B",
                             gnx::gfx::Color{62, 72, 108, 255});

            hints = {{"B", ui("Cancelar inicio", "Cancel launch")},
                     {"+", ui("Salir", "Exit")}};
        } else if (libraryInFlight || !libraryReady) {
            drawMessageCard(
                ui("Sesion iniciada correctamente", "Signed in successfully"),
                std::string(ui("Cargando tu biblioteca", "Loading your library")) +
                    std::string(static_cast<int>((ticks / 450) % 4), '.'),
                ui("Consultando tus juegos sin bloquear la interfaz.",
                   "Fetching your games without freezing the interface."),
                libraryNotice, false, true);
            hints = {{"+", ui("Salir", "Exit")}};
        } else if (!libraryOk) {
            drawMessageCard(
                ui("No se pudo cargar la biblioteca",
                   "Could not load the library"),
                libraryError,
                ui("Presiona Y para reintentar o abre Ajustes para cerrar sesion.",
                   "Press Y to retry or open Settings to sign out."),
                "", true, false);
            hints = {{"Y", ui("Reintentar", "Retry")},
                     {"-", ui("Ajustes", "Settings")},
                     {"+", ui("Salir", "Exit")}};
        } else if (libraryGames.empty()) {
            drawMessageCard(
                ui("Tu biblioteca esta conectada", "Your library is connected"),
                ui("Boosteroid no devolvio juegos instalados en esta cuenta.",
                   "Boosteroid returned no installed games for this account."),
                ui("Agrega juegos a Mi biblioteca y presiona R3 para recargar.",
                   "Add games to My Library and press R3 to refresh."),
                "", false, false);
            hints = {{"R3", ui("Recargar", "Refresh")},
                     {"-", ui("Ajustes", "Settings")},
                     {"+", ui("Salir", "Exit")}};
        } else {
            constexpr int kColumns = 5;
            constexpr int kRows = 2;
            constexpr int kPageSize = kColumns * kRows;
            constexpr int kCardWidth = 332;
            constexpr int kCardHeight = 272;
            constexpr int kGapX = 24;
            constexpr int kGapY = 24;
            constexpr int kGridX = 82;
            constexpr int kGridY = 188;

            // --- Top bar: tabs, search, profile ---
            const auto tabLabel = [&](LibraryTab tab) -> std::string {
                if (tab == LibraryTab::All) return ui("TODOS", "ALL");
                if (tab == LibraryTab::Favorites)
                    return ui("FAVORITOS", "FAVORITES");
                return ui("RECIENTES", "RECENT");
            };
            const LibraryTab tabs[3] = {LibraryTab::All, LibraryTab::Favorites,
                                        LibraryTab::Recent};
            gui::draw_badge(gfx, 470, 28, "ZL", 48);
            for (int i = 0; i < 3; ++i) {
                gui::draw_chip(gfx, {550 + i * 200, 26, 190, 52}, tabLabel(tabs[i]),
                               libraryTab == tabs[i]);
            }
            gui::draw_badge(gfx, 1162, 28, "ZR", 48);

            const SDL_Rect searchRect = {1300, 26, 380, 52};
            gfx.fill_round(searchRect, 26, gnx::gfx::Color{255, 255, 255, 18});
            if (!searchQuery.empty()) {
                gfx.stroke_round(searchRect, 26, 2, gui::kAccent);
            }
            gui::draw_badge(gfx, searchRect.x + 6, searchRect.y + 6, "Y", 40);
            const std::string searchLabel = searchQuery.empty()
                ? ui("Buscar juegos", "Search games")
                : searchQuery;
            gfx.text(gui::fit(gfx, searchLabel, searchRect.w - 80),
                     searchRect.x + 62, searchRect.y + 11,
                     gnx::gfx::FontSize::Small,
                     searchQuery.empty() ? gui::kTextDim : gui::kText);

            const std::string nick = libraryUser.nickname;
            gfx.fill_circle(1730, 52, 26, gui::kAccent);
            gfx.text_centered(nick.empty() ? std::string("Z")
                                           : std::string(1, static_cast<char>(
                                                 std::toupper(static_cast<unsigned char>(nick[0])))),
                              1730, 30, gnx::gfx::FontSize::Body,
                              gnx::gfx::Color{22, 12, 4});

            // --- Section title ---
            const std::string owner = nick.empty()
                ? ui("Mi biblioteca", "My library")
                : std::string(ui("Biblioteca de ", "Library of ")) + nick;
            gfx.text(gui::fit(gfx, owner, 1000, gnx::gfx::FontSize::Body), 82,
                     124, gnx::gfx::FontSize::Body, gui::kText);
            gfx.text_right(std::to_string(visibleGames.size()) + " / " +
                               std::to_string(libraryGames.size()) + " " +
                               ui("juegos", "games"),
                           1838, 130, gnx::gfx::FontSize::Small, gui::kTextDim);

            if (visibleGames.empty()) {
                std::string emptyTitle;
                std::string emptyHelp;
                if (!searchQuery.empty()) {
                    emptyTitle = ui("No encontramos juegos con esa busqueda",
                                    "No games matched your search");
                    emptyHelp = ui("Presiona Y y borra el texto para mostrar todo.",
                                   "Press Y and clear the text to show everything.");
                } else if (libraryTab == LibraryTab::Favorites) {
                    emptyTitle = ui("Todavia no tienes favoritos",
                                    "You do not have favorites yet");
                    emptyHelp = ui("En Todos o Recientes, presiona X sobre un juego.",
                                   "In All or Recent, press X on a game.");
                } else {
                    emptyTitle = ui("Todavia no hay juegos recientes",
                                    "There are no recent games yet");
                    emptyHelp = ui("Los juegos apareceran aqui cuando los inicies.",
                                   "Games appear here after you launch them.");
                }
                const SDL_Rect emptyRect = {360, 330, 1200, 380};
                gui::draw_panel(gfx, emptyRect, 32);
                gfx.text_centered(gui::fit(gfx, emptyTitle, emptyRect.w - 80,
                                           gnx::gfx::FontSize::Title),
                                  emptyRect.x + emptyRect.w / 2,
                                  emptyRect.y + 120, gnx::gfx::FontSize::Title,
                                  gui::kText);
                gfx.text_centered(gui::fit(gfx, emptyHelp, emptyRect.w - 80,
                                           gnx::gfx::FontSize::Body),
                                  emptyRect.x + emptyRect.w / 2,
                                  emptyRect.y + 235, gnx::gfx::FontSize::Body,
                                  gui::kTextDim);
            } else {
                const std::size_t pageStart =
                    (selectedGame / static_cast<std::size_t>(kPageSize)) *
                    kPageSize;
                const std::size_t pageEnd = std::min(
                    visibleGames.size(),
                    pageStart + static_cast<std::size_t>(kPageSize));

                // Cards are drawn in order; the focused one goes last so its
                // halo is not covered by its neighbours.
                const auto drawCard = [&](std::size_t index) {
                    const int slot = static_cast<int>(index - pageStart);
                    const int column = slot % kColumns;
                    const int row = slot / kColumns;
                    const SDL_Rect card = {
                        kGridX + column * (kCardWidth + kGapX),
                        kGridY + row * (kCardHeight + kGapY),
                        kCardWidth,
                        kCardHeight,
                    };
                    const ZERODROID::GameItem& game =
                        libraryGames[visibleGames[index]];
                    const std::string& coverUrl = game.posterUrl.empty()
                        ? game.bannerUrl : game.posterUrl;
                    const std::string coverKey = std::to_string(game.id);
                    gui::GameCardInfo info;
                    info.cover = covers->get(coverKey, coverUrl);
                    info.title = game.title;
                    std::string platform = game.store.empty()
                        ? game.platform : game.store;
                    if (platform.empty()) platform = "Boosteroid Cloud";
                    info.subtitle = platform;
                    const bool unavailable = coverUrl.empty() ||
                                             covers->has_result(coverKey);
                    info.cover_message = unavailable
                        ? ui("Sin caratula", "No cover")
                        : ui("Cargando imagen", "Loading image");
                    info.selected = index == selectedGame;
                    info.favorite = contains_game_id(
                        serverSettings.favoriteGameIds, game.id);
                    gui::draw_game_card(gfx, gfx.renderer(), card, info, ticks);
                };
                for (std::size_t index = pageStart; index < pageEnd; ++index) {
                    if (index != selectedGame) drawCard(index);
                }
                drawCard(selectedGame);

                // --- Detail panel for the focused game ---
                const ZERODROID::GameItem& current =
                    libraryGames[visibleGames[selectedGame]];
                const SDL_Rect detail = {82, 778, 1756, 212};
                gui::draw_panel(gfx, detail, 30);
                const std::string& curUrl = current.posterUrl.empty()
                    ? current.bannerUrl : current.posterUrl;
                const SDL_Rect thumb = {detail.x + 16, detail.y + 16, 320, 180};
                SDL_Texture* curCover =
                    covers->get(std::to_string(current.id), curUrl);
                if (curCover) {
                    gui::draw_cover(gfx.renderer(), curCover, thumb);
                } else {
                    gfx.fill(thumb, gnx::gfx::Color{18, 23, 38});
                }
                gfx.mask_corners(thumb, 16, gnx::gfx::Color{25, 31, 49, 255});

                const int infoX = thumb.x + thumb.w + 36;
                gfx.text(gui::fit(gfx, current.title, 900,
                                  gnx::gfx::FontSize::Title),
                         infoX, detail.y + 22, gnx::gfx::FontSize::Title,
                         gui::kText);
                std::string curPlatform = current.store.empty()
                    ? current.platform : current.store;
                if (curPlatform.empty()) curPlatform = "Boosteroid Cloud";
                gfx.text(gui::fit(gfx, curPlatform, 900,
                                  gnx::gfx::FontSize::Body),
                         infoX, detail.y + 96, gnx::gfx::FontSize::Body,
                         gui::kAccentHi);
                if (!libraryNotice.empty()) {
                    gfx.text(gui::fit(gfx, libraryNotice, 900), infoX,
                             detail.y + 154, gnx::gfx::FontSize::Small,
                             gui::kWarn);
                }

                const bool isFav = contains_game_id(
                    serverSettings.favoriteGameIds, current.id);
                gui::draw_button(gfx, {detail.x + detail.w - 440,
                                       detail.y + 22, 410, 84},
                                 ui("JUGAR", "PLAY"), "A", gui::kAccent,
                                 gnx::gfx::Color{22, 12, 4});
                gui::draw_button(gfx, {detail.x + detail.w - 440,
                                       detail.y + 122, 410, 68},
                                 isFav ? ui("Quitar favorito", "Unfavorite")
                                       : ui("Favorito", "Favorite"),
                                 "X", gnx::gfx::Color{62, 72, 108, 255});

                const std::size_t page = selectedGame / kPageSize + 1;
                const std::size_t pages =
                    (visibleGames.size() + kPageSize - 1) / kPageSize;
                footerRight = std::string("L / R  ") + ui("Pagina ", "Page ") +
                              std::to_string(page) + " " + ui("de", "of") + " " +
                              std::to_string(pages);
            }

            hints = {{"D-PAD", ui("Mover", "Move")},
                     {"A", ui("Jugar", "Play")},
                     {"X", ui("Favorito", "Favorite")},
                     {"Y", ui("Buscar", "Search")},
                     {"-", ui("Ajustes", "Settings")},
                     {"+", ui("Salir", "Exit")}};
        }

        gui::draw_footer(gfx, hints, footerRight);

        // End Graphical Frame & Present SDL2 Buffer
        gfx.end_frame();
    }

    if (pollInFlight) pollFuture.wait();
    if (libraryInFlight) libraryFuture.wait();
    if (serverConfigInFlight) serverConfigFuture.wait();
    if (serverSaveInFlight) serverSaveFuture.wait();
    std::fprintf(stderr, "ZERODROID shutting down\n");
    if (dekoStreaming) {
        stream->end_deko_output();
        stream->stop();
        gfx.resume();
    }
    stream.reset();
    gnx::stream::Engine::global_shutdown();
    covers.reset();
    gfx.shutdown();
    gnx::Http::global_cleanup();
    if (romfsReady) romfsExit();
    if (plReady) plExit();
    if (socketsReady) socketExit();
    return 0;
}
