#include "multiplayer/lobby_screen.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <deque>
#include <string>
#include <vector>

#include "agent_journal.h"
#include "game/game.h"
#include "game/gmouse.h"
#include "game/loadsave.h"
#include "game/gsound.h"
#include "game/object.h"
#include "game/options.h"
#include "game/palette.h"
#include "game/select.h"
#include "multiplayer/lobby_art.h"
#include "multiplayer/network_runtime.h"
#include "multiplayer/tcp_transport.h"
#include "plib/color/color.h"
#include "plib/gnw/button.h"
#include "plib/gnw/gnw.h"
#include "plib/gnw/grbuf.h"
#include "plib/gnw/input.h"
#include "plib/gnw/intrface.h"
#include "plib/gnw/kb.h"
#include "plib/gnw/mouse.h"
#include "plib/gnw/svga.h"
#include "plib/gnw/text.h"

namespace fallout {
namespace multiplayer {
namespace {

constexpr int kLobbyWidth = 640;
constexpr int kLobbyHeight = 480;
constexpr int kControlPanelTop = 216;
constexpr int kControlPanelBottom = 291;
constexpr int kControlHitPaddingX = 2;
constexpr int kControlHitPaddingY = 4;
constexpr int kControlMouseEnterEventBase = 1200;
constexpr int kControlMouseExitEventBase = 1300;
constexpr std::size_t kEndpointInputLimit = 96;
constexpr int kCopyInvite = 1400;
constexpr int kSelectNewGame = 1401;
constexpr int kSelectResume = 1402;
constexpr int kChatInput = 1403;
constexpr int kChatUp = 1404;
constexpr int kChatDown = 1405;
constexpr int kChatTextLeft = 174;
constexpr int kChatTextRight = 501;
constexpr int kChatInputY = 431;
constexpr std::size_t kMaxChatHistory = 16;
constexpr int kVisibleChatLines = 6;

enum class LobbyOption {
    Host,
    Join,
    ChooseCharacter,
    StartGame,
    Disconnect,
    Back,
    Count,
};

struct ControlDefinition {
    LobbyOption option;
    int key;
    int centerX;
    int width;
};

enum class ChatEntryResult {
    Cancelled,
    Sent,
    Failed,
};

constexpr std::array<ControlDefinition, static_cast<std::size_t>(LobbyOption::Count)> kControls = { {
    { LobbyOption::Host, KEY_1, 115, 38 },
    { LobbyOption::Join, KEY_2, 161, 38 },
    { LobbyOption::ChooseCharacter, KEY_3, 214, 48 },
    { LobbyOption::StartGame, KEY_4, 282, 48 },
    { LobbyOption::Disconnect, KEY_6, 418, 50 },
    { LobbyOption::Back, KEY_7, 478, 38 },
} };

constexpr int controlIndexAt(int x, int y)
{
    if (y < kControlPanelTop + 8 - kControlHitPaddingY
        || y >= kControlPanelBottom - 4 + kControlHitPaddingY) {
        return -1;
    }
    for (std::size_t index = 0; index < kControls.size(); index++) {
        const ControlDefinition& control = kControls[index];
        int left = control.centerX - control.width / 2 - kControlHitPaddingX;
        int right = control.centerX + (control.width + 1) / 2 + kControlHitPaddingX;
        if (x >= left && x < right) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

static_assert(controlIndexAt(115, 267) == static_cast<int>(LobbyOption::Host));
static_assert(controlIndexAt(161, 267) == static_cast<int>(LobbyOption::Join));
static_assert(controlIndexAt(214, 267) == static_cast<int>(LobbyOption::ChooseCharacter));
static_assert(controlIndexAt(282, 267) == static_cast<int>(LobbyOption::StartGame));
static_assert(controlIndexAt(342, 267) == -1);
static_assert(controlIndexAt(418, 267) == static_cast<int>(LobbyOption::Disconnect));
static_assert(controlIndexAt(478, 267) == static_cast<int>(LobbyOption::Back));

const CharacterCreationSheet* sheetForPlayer(PlayerId playerId)
{
    return networkRuntimeSheet(playerId);
}

enum class SetupMode { None, Host, Join };

struct LobbyView {
    SetupMode setup = SetupMode::None;
    std::string input;
    std::size_t cursor = 0;
    std::size_t playerCount = 2;
    std::string lanAddress;
    std::string recovery;
    bool resume = false;
    std::size_t chatOffset = 0;
};

std::string playerChatLabel(PlayerId playerId)
{
    return "0" + std::to_string(playerId.value) + " " + networkRuntimePlayerName(playerId);
}

std::string terminalStatus()
{
    std::string status = networkRuntimeStatus();
    constexpr const char* prefix = "MULTIPLAYER";
    if (status.rfind(prefix, 0) == 0) {
        status.erase(0, std::char_traits<char>::length(prefix));
    }
    while (!status.empty() && status.front() == ' ') {
        status.erase(0, 1);
    }
    if (!status.empty() && status.front() == ':') {
        status.erase(0, 1);
        if (!status.empty() && status.front() == ' ') {
            status.erase(0, 1);
        }
    }
    return status;
}

bool canStartGame()
{
    return networkRuntimeMode() == NetworkLaunchMode::Host
        && networkRuntimeConnected()
        && !networkRuntimeFailed()
        && networkRuntimeLobbyReady();
}

bool controlEnabled(LobbyOption option)
{
    switch (option) {
    case LobbyOption::ChooseCharacter:
        return networkRuntimeConnected() && !networkRuntimeFailed() && networkRuntimeLocalSheet() == nullptr;
    case LobbyOption::StartGame:
        return canStartGame();
    case LobbyOption::Disconnect:
        return networkRuntimeMode() != NetworkLaunchMode::Disabled;
    case LobbyOption::Host:
    case LobbyOption::Join:
        return networkRuntimeMode() == NetworkLaunchMode::Disabled || networkRuntimeFailed();
    case LobbyOption::Back:
        return true;
    case LobbyOption::Count:
        break;
    }
    return false;
}

bool parseLobbyInvite(std::string endpoint, std::size_t& count, std::string& target)
{
    // Plain endpoints still support the manually selected party size.
    const auto separator = endpoint.find('#');
    if (separator != std::string::npos) {
        if (endpoint.size() != separator + 2 || endpoint.back() < '2'
            || endpoint.back() > '0' + kMaximumSessionPlayers) return false;
        count = endpoint.back() - '0';
        endpoint.resize(separator);
    }

    std::string host;
    std::uint16_t port;
    if (!parseNetworkJoinEndpoint(endpoint, host, port)) return false;
    target = std::move(endpoint);
    return true;
}

int paletteColor(int red, int green, int blue)
{
    return colorTable[(red << 10) | (green << 5) | blue];
}

void drawFilledCircle(unsigned char* buffer, int centerX, int centerY, int radius, int color)
{
    for (int y = -radius; y <= radius; y++) {
        for (int x = -radius; x <= radius; x++) {
            if (x * x + y * y <= radius * radius) {
                buffer[(centerY + y) * kLobbyWidth + centerX + x] = color;
            }
        }
    }
}

void drawLamp(unsigned char* buffer, int centerX, int centerY, bool lit, bool green)
{
    int dark = paletteColor(4, 3, 2);
    int rim = paletteColor(18, 15, 8);
    int lamp = green
        ? paletteColor(lit ? 3 : 2, lit ? 31 : 10, lit ? 4 : 2)
        : paletteColor(lit ? 31 : 10, lit ? 6 : 3, 2);
    drawFilledCircle(buffer, centerX, centerY, 5, dark);
    drawFilledCircle(buffer, centerX, centerY, 4, rim);
    drawFilledCircle(buffer, centerX, centerY, 3, lamp);
    if (lit) {
        buffer[(centerY - 1) * kLobbyWidth + centerX - 1] = paletteColor(31, 31, 20);
    }
}

void drawHardwareState(unsigned char* buffer, int highlightedOption, const LobbyView& view)
{
    for (const ControlDefinition& control : kControls) {
        if (highlightedOption == static_cast<int>(control.option) && view.setup == SetupMode::None) {
            int left = control.centerX - control.width / 2;
            if (controlEnabled(control.option)) {
                lighten_buf(buffer + kLobbyWidth * 226 + left, control.width, 58, kLobbyWidth);
            }
            draw_box(buffer, kLobbyWidth, left, 224, left + control.width, 286, colorTable[32747]);
        }
    }

    if (view.setup != SetupMode::None || !canStartGame()) {
        // The guard covers the red switch while the host cannot launch.
        const int edge = paletteColor(17, 13, 8);
        const int dark = paletteColor(8, 7, 5);
        const int stripe = paletteColor(14, 11, 6);
        for (int y = 236; y <= 283; ++y) {
            for (int x = 264; x <= 299; ++x) {
                buffer[y * kLobbyWidth + x] = (x + y) % 16 < 7 ? stripe : dark;
            }
        }
        draw_box(buffer, kLobbyWidth, 264, 236, 299, 283, edge);
        draw_line(buffer, kLobbyWidth, 274, 277, 289, 277, edge);
    } else {
        drawFilledCircle(buffer, 282, 269, 7, paletteColor(30, 7, 3));
        drawFilledCircle(buffer, 281, 267, 3, paletteColor(31, 16, 7));
    }

    const auto mode = networkRuntimeMode();
    const bool live = networkRuntimeConnected() && !networkRuntimeFailed();
    const bool ready = live && networkRuntimeLocalSheet() != nullptr;
    drawLamp(buffer, 114, 246, view.setup == SetupMode::Host
        || (mode == NetworkLaunchMode::Host && !networkRuntimeFailed() && networkRuntimeHostPort() != 0), false);
    drawLamp(buffer, 162, 246, view.setup == SetupMode::Join || (mode == NetworkLaunchMode::Join && !networkRuntimeFailed()), false);
    drawLamp(buffer, 213, 246, live, ready);
    drawLamp(buffer, 330, 262, live && !ready, false);
    drawLamp(buffer, 380, 262, ready, true);
    buf_fill(buffer + 344 * kLobbyWidth + 128, 35, 95, kLobbyWidth, paletteColor(2, 4, 2));
    drawLamp(buffer, 145, 375, live, true);
    int oldFont = text_curr();
    text_font(101);
    text_to_buf(buffer + 389 * kLobbyWidth + 135, "LINK", 27, kLobbyWidth, paletteColor(29, 24, 10));
    text_font(oldFont);

    if (live) {
        const int needleX = 563;
        const int needleY = 248;
        draw_line(buffer, kLobbyWidth, 546, 274, needleX, needleY, paletteColor(26, 3, 2));
        draw_line(buffer, kLobbyWidth, 547, 274, needleX + 1, needleY, paletteColor(31, 5, 2));
    }
}

std::vector<std::string> wrappedChatLines(const std::deque<LobbyChatMessage>& messages)
{
    std::vector<std::string> lines;
    const int maxWidth = kChatTextRight - kChatTextLeft - 4;
    for (const LobbyChatMessage& message : messages) {
        std::string prefix = playerChatLabel(message.playerId) + ": ";
        std::string line = prefix;
        for (char ch : message.text) {
            std::string candidate = line + ch;
            if (text_width(candidate.c_str()) > maxWidth && line.size() > prefix.size()) {
                lines.push_back(line);
                line = "  ";
            }
            line.push_back(ch);
        }
        lines.push_back(line);
    }
    return lines;
}

void drawChatTerminal(unsigned char* buffer, const std::deque<LobbyChatMessage>& chatMessages, std::size_t offset)
{
    int green = colorTable[992];
    int dimGreen = colorTable[8804];

    int oldFont = text_curr();
    text_font(101);

    std::vector<std::string> lines = wrappedChatLines(chatMessages);
    const auto maxOffset = lines.size() > kVisibleChatLines ? lines.size() - kVisibleChatLines : 0;
    const auto firstLine = maxOffset - std::min(offset, maxOffset);
    const auto lastLine = std::min(lines.size(), firstLine + kVisibleChatLines);
    int y = 348;
    if (lines.empty()) {
        text_to_buf(buffer + kLobbyWidth * y + kChatTextLeft,
            networkRuntimeConnected() ? "CHANNEL OPEN. NO MESSAGES." : "CHANNEL CLOSED.",
            kChatTextRight - kChatTextLeft,
            kLobbyWidth,
            dimGreen);
    } else {
        for (std::size_t index = firstLine; index < lastLine; index++) {
            text_to_buf(buffer + kLobbyWidth * y + kChatTextLeft,
                lines[index].c_str(),
                kChatTextRight - kChatTextLeft,
                kLobbyWidth,
                green);
            y += text_height();
        }
    }

    const char* prompt = networkRuntimeConnected()
        ? "> TYPE A MESSAGE / ENTER TO SEND"
        : "> CHAT OPENS AFTER CONNECTING";
    text_to_buf(buffer + kLobbyWidth * kChatInputY + kChatTextLeft,
        prompt,
        kChatTextRight - kChatTextLeft,
        kLobbyWidth,
        networkRuntimeConnected() ? green : dimGreen);
    text_font(oldFont);
}

std::string seatStatus(PlayerId player)
{
    if (networkRuntimeSheet(player) != nullptr) return "READY";
    if (networkRuntimeLobbySeatConnected(player)) return "CHOOSING";
    return networkRuntimeMode() == NetworkLaunchMode::Join ? "AWAITING" : "EMPTY";
}

std::string inviteFor(const LobbyView& view)
{
    if (view.lanAddress.empty() || networkRuntimeHostPort() == 0) return {};
    return view.lanAddress + ":" + std::to_string(networkRuntimeHostPort())
        + "#" + std::to_string(networkRuntimePlayerCount());
}

std::string screenSignature(const std::string& notice, int highlightedOption,
    const std::deque<LobbyChatMessage>& chatMessages, const LobbyView& view)
{
    std::string signature = std::string(networkRuntimeStatus()) + "\n" + notice
        + "\n" + std::to_string(highlightedOption)
        + "\n" + std::to_string(networkRuntimePresentedPlayerId().value)
        + "\n" + std::to_string(static_cast<int>(view.setup)) + "/" + view.input
        + "/" + std::to_string(view.cursor) + "/" + std::to_string(view.playerCount)
        + "/" + std::to_string(view.resume) + "/" + view.recovery + "/" + view.lanAddress
        + "/" + std::to_string(view.chatOffset);
    for (std::uint32_t id = 1; id <= networkRuntimePlayerCount(); ++id) {
        const PlayerId player { id };
        signature += "\n" + networkRuntimePlayerName(player) + "/" + seatStatus(player);
    }
    for (const auto& message : chatMessages) {
        signature += "\n" + std::to_string(message.playerId.value) + ":" + message.text;
    }
    return signature;
}

void drawLobby(int window, const std::vector<unsigned char>& background,
    const std::string& notice, int highlightedOption,
    const std::deque<LobbyChatMessage>& chatMessages, const LobbyView& view)
{
    auto* buffer = win_get_buf(window);
    buf_to_buf(const_cast<unsigned char*>(background.data()), kLobbyWidth, kLobbyHeight,
        kLobbyWidth, buffer, kLobbyWidth);
    for (int y = 20; y < 206; ++y) {
        for (int x = 149; x < 491; ++x) {
            auto& pixel = buffer[y * kLobbyWidth + x];
            pixel = intensityColorTable[pixel][107];
        }
    }
    const int green = paletteColor(22, 30, 13);
    const int dim = paletteColor(15, 22, 10);
    const int amber = paletteColor(30, 25, 12);
    auto put = [&](const std::string& text, int x, int y, int width, int color) {
        text_to_buf(buffer + kLobbyWidth * y + x, text.c_str(), width, kLobbyWidth, color);
    };
    const int oldFont = text_curr();
    text_font(104);
    const char* title = view.setup == SetupMode::Join ? "JOIN A GAME"
        : view.setup == SetupMode::Host ? "HOST A GAME" : "MULTIPLAYER NETWORK";
    const int titleX = (kLobbyWidth - text_width(title)) / 2;
    put(title, titleX, 24, kLobbyWidth - titleX, green);
    draw_line(buffer, kLobbyWidth, 154, 57, 486, 57, dim);
    text_font(101);

    if (view.setup != SetupMode::None) {
        const bool join = view.setup == SetupMode::Join;
        put(join ? "HOST ADDRESS OR INVITE" : "HOST PORT", 165, 69, 320, green);
        draw_box(buffer, kLobbyWidth, 163, 85, 479, 109, dim);
        std::size_t first = 0;
        while (text_width(view.input.substr(first, view.cursor - first).c_str()) > 292) ++first;
        put(view.input.substr(first), 170, 92, 301, green);
        const int cursorX = 170 + text_width(view.input.substr(first, view.cursor - first).c_str());
        draw_line(buffer, kLobbyWidth, cursorX, 102, cursorX + 4, 102, green);
        put("PARTY SIZE: " + std::to_string(view.playerCount) + "   UP/DOWN TO CHANGE", 165, 122, 320, dim);
        put(join ? "JOIN / ENTER CONNECT     BACK / ESC CANCEL"
                 : "HOST / ENTER LISTEN      BACK / ESC CANCEL",
            165, 149, 320, green);
        put(notice.empty() && join ? "PASTE AN INVITE WITH CTRL+V" : notice, 165, 175, 320, amber);
    } else {
        const auto mode = networkRuntimeMode();
        const bool host = mode == NetworkLaunchMode::Host;
        const auto local = networkRuntimePresentedPlayerId();
        const auto count = networkRuntimePlayerCount();
        unsigned ready = 0;
        unsigned empty = 0;
        unsigned choosing = 0;
        for (std::uint32_t id = 1; id <= count; ++id) {
            const PlayerId player { id };
            const auto status = seatStatus(player);
            const int y = 80 + (id - 1) * 17;
            const bool you = player == local && mode != NetworkLaunchMode::Disabled
                && networkRuntimeLobbySeatConnected(player);
            if (you) buf_fill(buffer + y * kLobbyWidth + 156, 326, 13, kLobbyWidth, paletteColor(5, 8, 3));
            put("0" + std::to_string(id), 165, y + 2, 23, dim);
            put(status == "READY" ? networkRuntimePlayerName(player)
                                  : status == "EMPTY" ? "OPEN SEAT" : "PLAYER " + std::to_string(id),
                193, y + 2, 125, green);
            std::string role = player == kHostPlayerId ? "HOST" : "GUEST";
            if (you) role += " / YOU";
            if (status != "EMPTY") put(role, 321, y + 2, 77, dim);
            put(status, 402, y + 2, 80, status == "READY" ? green : status == "CHOOSING" ? amber : dim);
            ready += status == "READY";
            empty += status == "EMPTY";
            choosing += status == "CHOOSING";
        }
        put("PARTY ROSTER", 165, 64, 140, dim);
        const auto readyLabel = std::to_string(ready) + "/" + std::to_string(count) + " READY";
        put(readyLabel, 480 - text_width(readyLabel.c_str()), 64, 100, dim);
        draw_line(buffer, kLobbyWidth, 154, 151, 486, 151, dim);

        std::string next;
        if (networkRuntimeFailed()) next = terminalStatus();
        else if (mode == NetworkLaunchMode::Disabled) next = "HOST A GAME OR JOIN A FRIEND";
        else if (!networkRuntimeConnected()) next = host ? "WAITING FOR A PLAYER TO JOIN" : "CONNECTING TO HOST...";
        else if (networkRuntimeLocalSheet() == nullptr) next = "CHOOSE YOUR CHARACTER";
        else if (!host && networkRuntimeLobbyReady()) next = "WAITING FOR HOST TO START";
        else if (canStartGame() && view.recovery.empty() && !view.resume) next = "PARTY READY. PRESS START.";
        else if (host && !canStartGame()) {
            if (choosing != 0) next = std::to_string(choosing) + " CHOOSING";
            if (empty != 0) {
                if (!next.empty()) next += " / ";
                next += std::to_string(empty) + (empty == 1 ? " SEAT OPEN" : " SEATS OPEN");
            }
        }
        if (canStartGame() && (view.resume || !view.recovery.empty())) {
            buf_fill(buffer + 158 * kLobbyWidth + (view.resume ? 251 : 163),
                view.resume ? 68 : 82, 15, kLobbyWidth, paletteColor(7, 12, 4));
            put("NEW GAME [N]", 165, 161, 84, view.resume ? dim : green);
            put("RESUME [R]", 253, 161, 84, view.resume ? green : dim);
            put("START CONFIRMS", 364, 161, 116, dim);
            put(view.resume ? (view.recovery.empty() ? "RECOVERY SAVE NOT AVAILABLE" : view.recovery)
                            : "START A NEW CAMPAIGN",
                165, 182, 320, green);
        } else {
            put(next.empty() ? terminalStatus() : next, 165, 161, 320, green);
            if (host && !networkRuntimeFailed() && networkRuntimeHostPort() != 0) {
                const auto invite = inviteFor(view);
                if (!invite.empty()) {
                    put("LAN " + invite, 165, 182, 252, dim);
                    put("COPY [I]", 415, 182, 69, amber);
                } else {
                    put("PORT " + std::to_string(networkRuntimeHostPort())
                            + " / " + std::to_string(count) + " PLAYERS", 165, 182, 320, dim);
                }
            }
        }
        if (!notice.empty()) put(notice, 165, 199, 320, amber);
    }
    text_font(oldFont);
    drawHardwareState(buffer, highlightedOption, view);
    drawChatTerminal(buffer, chatMessages, view.chatOffset);
    win_draw(window);
}

int registerControlHotspot(int window, const ControlDefinition& control)
{
    int optionIndex = static_cast<int>(control.option);
    int button = win_register_button(window,
        control.centerX - control.width / 2 - kControlHitPaddingX,
        kControlPanelTop + 8 - kControlHitPaddingY,
        control.width + kControlHitPaddingX * 2,
        kControlPanelBottom - kControlPanelTop - 12 + kControlHitPaddingY * 2,
        kControlMouseEnterEventBase + optionIndex,
        kControlMouseExitEventBase + optionIndex,
        -1,
        control.key,
        nullptr,
        nullptr,
        nullptr,
        0);
    if (button != -1) {
        win_register_button_sound_func(button, gsound_red_butt_press, gsound_red_butt_release);
    }
    return button;
}

void appendChatMessage(std::deque<LobbyChatMessage>& messages, LobbyChatMessage message)
{
    if (messages.size() == kMaxChatHistory) {
        messages.pop_front();
    }
    messages.push_back(std::move(message));
}

std::string trimmedChatText(const char* text)
{
    std::string value = text != nullptr ? text : "";
    auto isWhitespace = [](unsigned char ch) { return std::isspace(ch) != 0; };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), [&](char ch) {
        return !isWhitespace(static_cast<unsigned char>(ch));
    }));
    value.erase(std::find_if(value.rbegin(), value.rend(), [&](char ch) {
        return !isWhitespace(static_cast<unsigned char>(ch));
    }).base(), value.end());
    return value;
}

ChatEntryResult enterChatMessage(int window, std::deque<LobbyChatMessage>& messages)
{
    unsigned char* buffer = win_get_buf(window);
    int black = paletteColor(0, 0, 0);
    int green = colorTable[992];
    int oldFont = text_curr();
    text_font(101);
    buf_fill(buffer + kLobbyWidth * kChatInputY + kChatTextLeft,
        kChatTextRight - kChatTextLeft,
        text_height(),
        kLobbyWidth,
        black);
    text_to_buf(buffer + kLobbyWidth * kChatInputY + kChatTextLeft,
        ">",
        10,
        kLobbyWidth,
        green);
    win_draw(window);

    char input[kMaxLobbyChatMessageLength + 2] = {};
    int inputResult = win_input_str(window,
        input,
        static_cast<int>(kMaxLobbyChatMessageLength),
        kChatTextLeft + 12,
        kChatInputY,
        green,
        black);
    text_font(oldFont);
    if (inputResult != 0) {
        return ChatEntryResult::Cancelled;
    }

    std::string text = trimmedChatText(input);
    if (text.empty()) {
        return ChatEntryResult::Cancelled;
    }
    if (!networkRuntimeSendChatMessage(text.c_str())) {
        return ChatEntryResult::Failed;
    }
    PlayerId localPlayer = networkRuntimePresentedPlayerId();
    agentJournalWriteChat("outgoing",
        localPlayer.value,
        localPlayer == kHostPlayerId ? "HOST" : "GUEST",
        text.c_str());
    appendChatMessage(messages, LobbyChatMessage { localPlayer, std::move(text) });
    return ChatEntryResult::Sent;
}

} // namespace

MultiplayerLobbyScreenResult multiplayerLobbyScreen(bool recoveryLoadFailed)
{
    const int windowX = (screenGetWidth() - kLobbyWidth) / 2;
    const int windowY = (screenGetHeight() - kLobbyHeight) / 2;
    int window = win_add(windowX,
        windowY,
        kLobbyWidth,
        kLobbyHeight,
        256,
        WINDOW_MODAL | WINDOW_MOVE_ON_TOP);
    if (window == -1) {
        return MultiplayerLobbyScreenResult::Back;
    }

    bool cursorWasHidden = mouse_hidden();
    if (cursorWasHidden) {
        mouse_show();
    }
    loadColorTable("color.pal");
    palette_fade_to(cmap);

    std::vector<unsigned char> background;
    if (!loadLobbyHardwareArt(background)) {
        if (cursorWasHidden) {
            mouse_hide();
        }
        win_delete(window);
        return MultiplayerLobbyScreenResult::Back;
    }

    for (const ControlDefinition& control : kControls) {
        registerControlHotspot(window, control);
    }

    static std::string joinEndpoint;
    static std::string hostPort = std::to_string(kDefaultMultiplayerPort);
    LobbyView view;
    if (networkRuntimeMode() == NetworkLaunchMode::Host) view.lanAddress = tcpLocalRouteAddress();
    bool wasReady = false;
    bool returningFromRecovery = recoveryLoadFailed;
    std::string notice = recoveryLoadFailed ? "SAVE COULD NOT LOAD. PRESS START TO RETRY." : "";
    std::string drawnSignature;
    std::deque<LobbyChatMessage> chatMessages;
    int highlightedOption = -1;
    int pressedOption = -1;
    MultiplayerLobbyScreenResult result = MultiplayerLobbyScreenResult::Back;
    bool done = false;
    while (!done && game_user_wants_to_quit == 0) {
        sharedFpsLimiter.mark();

        while (std::optional<LobbyChatMessage> message = networkRuntimeTakeChatMessage()) {
            agentJournalWriteChat("incoming",
                message->playerId.value,
                message->playerId == kHostPlayerId ? "HOST" : "GUEST",
                message->text.c_str());
            appendChatMessage(chatMessages, std::move(*message));
        }

        if (networkRuntimeMode() == NetworkLaunchMode::Join && networkRuntimeStartRequested()) {
            result = MultiplayerLobbyScreenResult::StartGame;
            break;
        }

        const bool ready = canStartGame();
        if (ready && !wasReady) {
            view.recovery = MultiplayerRecoverySaveSummary();
            view.resume = returningFromRecovery || !view.recovery.empty();
            returningFromRecovery = false;
            highlightedOption = static_cast<int>(LobbyOption::StartGame);
        }
        wasReady = ready;

        std::string signature = screenSignature(notice, highlightedOption, chatMessages, view);
        if (signature != drawnSignature) {
            drawnSignature = signature;
            drawLobby(window, background, notice, highlightedOption, chatMessages, view);
        }

        int keyCode = get_input();
        int mouseButtons = mouse_get_buttons();
        int mouseX;
        int mouseY;
        mouseGetPositionInWindow(window, &mouseX, &mouseY);
        int mouseOption = controlIndexAt(mouseX, mouseY);
        bool activatedControl = false;
        if ((mouseButtons & MOUSE_EVENT_LEFT_BUTTON_DOWN) != 0) {
            pressedOption = mouseOption;
        }
        if ((mouseButtons & MOUSE_EVENT_LEFT_BUTTON_UP) != 0) {
            bool hoverEvent = (keyCode >= kControlMouseEnterEventBase
                                  && keyCode < kControlMouseEnterEventBase + static_cast<int>(LobbyOption::Count))
                || (keyCode >= kControlMouseExitEventBase
                    && keyCode < kControlMouseExitEventBase + static_cast<int>(LobbyOption::Count));
            if ((keyCode == -1 || keyCode == -2 || hoverEvent)
                && pressedOption != -1
                && pressedOption == mouseOption) {
                keyCode = kControls[pressedOption].key;
            }
            activatedControl = pressedOption != -1 && pressedOption == mouseOption;
            if ((keyCode == -1 || keyCode == -2) && mouseOption == -1 && view.setup == SetupMode::None) {
                if (mouseY >= 155 && mouseY < 177 && ready && (view.resume || !view.recovery.empty())) {
                    if (mouseX >= 163 && mouseX < 246) keyCode = kSelectNewGame;
                    if (mouseX >= 250 && mouseX < 324) keyCode = kSelectResume;
                } else if (mouseY >= 179 && mouseY < 196 && mouseX >= 414 && mouseX < 485
                    && (!ready || (view.recovery.empty() && !view.resume))) {
                    keyCode = kCopyInvite;
                } else if (mouseY >= 423 && mouseY < 445 && mouseX >= kChatTextLeft && mouseX <= 516) {
                    keyCode = kChatInput;
                } else if (mouseX >= 503 && mouseX <= 518 && mouseY >= 344 && mouseY < 423) {
                    keyCode = mouseY < 382 ? kChatUp : kChatDown;
                }
            }
            pressedOption = -1;
        }
        if (keyCode >= kControlMouseEnterEventBase
            && keyCode < kControlMouseEnterEventBase + static_cast<int>(LobbyOption::Count)) {
            highlightedOption = keyCode - kControlMouseEnterEventBase;
            keyCode = -1;
        } else if (keyCode >= kControlMouseExitEventBase
            && keyCode < kControlMouseExitEventBase + static_cast<int>(LobbyOption::Count)) {
            if (highlightedOption == keyCode - kControlMouseExitEventBase) {
                highlightedOption = -1;
            }
            keyCode = -1;
        }

        if (view.setup != SetupMode::None) {
            const bool host = view.setup == SetupMode::Host;
            if (keyCode == KEY_ESCAPE || (activatedControl && keyCode == KEY_7)) {
                view.setup = SetupMode::None;
                notice.clear();
            } else if (keyCode == KEY_RETURN || (activatedControl
                           && keyCode == (host ? KEY_1 : KEY_2))) {
                std::size_t playerCount = view.playerCount;
                std::uint16_t port = kDefaultMultiplayerPort;
                std::string target;
                const bool valid = host
                    ? !view.input.empty() && parseNetworkJoinEndpoint("127.0.0.1:" + view.input, target, port)
                    : parseLobbyInvite(view.input, playerCount, target);
                if (!valid) {
                    notice = host ? "ENTER A PORT FROM 1 TO 65535" : "CHECK THE ADDRESS OR INVITE";
                } else {
                    if (host) hostPort = view.input;
                    else joinEndpoint = view.input;
                    const bool started = networkRuntimeSetPlayerCount(playerCount)
                        && (host ? networkRuntimeHost(port) : networkRuntimeJoin(target.c_str()));
                    if (started) {
                        view.setup = SetupMode::None;
                        view.lanAddress = host ? tcpLocalRouteAddress() : std::string {};
                        chatMessages.clear();
                        view.chatOffset = 0;
                        notice.clear();
                    } else {
                        notice = terminalStatus();
                    }
                }
            } else if (keyCode == KEY_ARROW_UP || keyCode == KEY_ARROW_DOWN) {
                const auto count = static_cast<int>(view.playerCount) + (keyCode == KEY_ARROW_UP ? 1 : -1);
                view.playerCount = std::clamp(count, 2, static_cast<int>(kMaximumSessionPlayers));
            } else if (keyCode == KEY_CTRL_V) {
                char* clipboard = SDL_GetClipboardText();
                if (clipboard != nullptr) {
                    const std::string pasted = trimmedChatText(clipboard);
                    SDL_free(clipboard);
                    if (pasted.size() <= kEndpointInputLimit
                        && std::all_of(pasted.begin(), pasted.end(), [](unsigned char ch) { return ch >= 33 && ch <= 126; })) {
                        view.input = pasted;
                        view.cursor = view.input.size();
                    }
                }
            } else if (keyCode == KEY_HOME) view.cursor = 0;
            else if (keyCode == KEY_END) view.cursor = view.input.size();
            else if (keyCode == KEY_ARROW_LEFT && view.cursor > 0) --view.cursor;
            else if (keyCode == KEY_ARROW_RIGHT && view.cursor < view.input.size()) ++view.cursor;
            else if (keyCode == KEY_BACKSPACE && view.cursor > 0) view.input.erase(--view.cursor, 1);
            else if (keyCode == KEY_DELETE && view.cursor < view.input.size()) view.input.erase(view.cursor, 1);
            else if (!activatedControl && keyCode >= 33 && keyCode <= 126 && view.input.size() < kEndpointInputLimit) {
                view.input.insert(view.cursor++, 1, static_cast<char>(keyCode));
            }
            renderPresent();
            sharedFpsLimiter.throttle();
            continue;
        }

        if (keyCode == KEY_ARROW_RIGHT || keyCode == KEY_ARROW_DOWN || keyCode == KEY_TAB
            || keyCode == KEY_ARROW_LEFT || keyCode == KEY_ARROW_UP) {
            const int size = static_cast<int>(kControls.size());
            const int step = keyCode == KEY_ARROW_LEFT || keyCode == KEY_ARROW_UP ? -1 : 1;
            int next = highlightedOption < 0 ? (step > 0 ? size - 1 : 0) : highlightedOption;
            do {
                next = (next + step + size) % size;
            } while (!controlEnabled(kControls[next].option));
            highlightedOption = next;
            keyCode = -1;
        } else if (keyCode == KEY_SPACE && highlightedOption != -1) {
            keyCode = kControls[highlightedOption].key;
        }

        switch (keyCode) {
        case KEY_1:
        case KEY_UPPERCASE_H:
        case KEY_LOWERCASE_H:
            if (controlEnabled(LobbyOption::Host)) {
                view.setup = SetupMode::Host;
                view.input = hostPort;
                view.cursor = view.input.size();
                view.playerCount = networkRuntimePlayerCount();
                notice.clear();
            }
            break;
        case KEY_2:
        case KEY_UPPERCASE_J:
        case KEY_LOWERCASE_J:
            if (controlEnabled(LobbyOption::Join)) {
                view.setup = SetupMode::Join;
                view.input = joinEndpoint;
                view.cursor = view.input.size();
                view.playerCount = networkRuntimePlayerCount();
                notice.clear();
            }
            break;
        case KEY_3:
        case KEY_UPPERCASE_C:
        case KEY_LOWERCASE_C:
            notice.clear();
            if (!networkRuntimeConnected()) {
                notice = "HOST OR JOIN A GAME FIRST.";
            } else if (networkRuntimeLocalSheet() != nullptr) {
                notice = "YOUR CHARACTER IS ALREADY READY.";
            } else {
                win_hide(window);
                if (select_character() == 2 && !networkRuntimeSubmitLocalCharacter(obj_dude)) {
                    notice = "THE CHARACTER COULD NOT JOIN THIS LOBBY.";
                }
                loadColorTable("color.pal");
                win_show(window);
                palette_fade_to(cmap);
                drawnSignature.clear();
            }
            break;
        case KEY_4:
        case KEY_UPPERCASE_S:
        case KEY_LOWERCASE_S:
            if (!canStartGame()) {
                notice = networkRuntimeMode() == NetworkLaunchMode::Join
                    ? "WAITING FOR HOST TO START" : "THE PARTY IS NOT READY";
            } else if (view.resume && MultiplayerRecoverySaveSummary().empty()) {
                notice = "RECOVERY UNAVAILABLE. CHECK SAVE AND RETRY.";
            } else if (view.resume) {
                // The main loop loads the save before committing the party to launch.
                result = MultiplayerLobbyScreenResult::ResumeRecovery;
                done = true;
            } else if (networkRuntimeRequestStart()) {
                result = MultiplayerLobbyScreenResult::StartGame;
                done = true;
            } else {
                notice = terminalStatus();
            }
            break;
        case kSelectNewGame:
        case KEY_UPPERCASE_N:
        case KEY_LOWERCASE_N:
            if (ready && (view.resume || !view.recovery.empty())) {
                view.resume = false;
                notice.clear();
            }
            break;
        case kSelectResume:
        case KEY_5:
        case KEY_UPPERCASE_R:
        case KEY_LOWERCASE_R:
            if (ready && (view.resume || !view.recovery.empty())) {
                view.resume = true;
                notice.clear();
            }
            break;
        case kCopyInvite:
        case KEY_UPPERCASE_I:
        case KEY_LOWERCASE_I:
            if (networkRuntimeMode() == NetworkLaunchMode::Host && !networkRuntimeFailed()) {
                const auto invite = inviteFor(view);
                if (!invite.empty()) {
                    notice = SDL_SetClipboardText(invite.c_str()) == 0
                        ? "LAN INVITE COPIED" : "COULD NOT COPY THE INVITE";
                }
            }
            break;
        case KEY_6:
        case KEY_UPPERCASE_D:
        case KEY_LOWERCASE_D:
            networkRuntimeDisconnect();
            chatMessages.clear();
            view.chatOffset = 0;
            notice.clear();
            break;
        case KEY_7:
        case KEY_UPPERCASE_B:
        case KEY_LOWERCASE_B:
        case KEY_ESCAPE:
            done = true;
            break;
        case kChatUp:
        case KEY_PAGE_UP: {
            const int oldFont = text_curr();
            text_font(101);
            const auto lines = wrappedChatLines(chatMessages).size();
            text_font(oldFont);
            if (lines > view.chatOffset + kVisibleChatLines) ++view.chatOffset;
            break;
        }
        case kChatDown:
        case KEY_PAGE_DOWN:
            if (view.chatOffset > 0) --view.chatOffset;
            break;
        case kChatInput:
        case KEY_RETURN:
            if (!networkRuntimeConnected()) {
                notice = "CONNECT BEFORE USING CHAT.";
            } else {
                ChatEntryResult chatResult = enterChatMessage(window, chatMessages);
                notice = chatResult == ChatEntryResult::Failed ? "MESSAGE NOT SENT." : "";
                if (chatResult == ChatEntryResult::Sent) view.chatOffset = 0;
            }
            drawnSignature.clear();
            break;
        case KEY_PLUS:
        case KEY_EQUAL:
            IncGamma();
            break;
        case KEY_MINUS:
        case KEY_UNDERSCORE:
            DecGamma();
            break;
        }

        renderPresent();
        sharedFpsLimiter.throttle();
    }

    if (cursorWasHidden) {
        mouse_hide();
    }
    win_delete(window);
    return result;
}

} // namespace multiplayer
} // namespace fallout
