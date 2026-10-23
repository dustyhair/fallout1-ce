// Execute the actual GNW prompt/input functions against guarded native-window
// adapters. This verifies full-length input survives a narrow visible field.
#include "plib/gnw/intrface.cc"

#include <cassert>
#include <cstdio>
#include <deque>
#include <string>
#include <vector>

namespace fallout {
bool GNW_win_init_flag = true;
int GNW_wcolor[6] {};
unsigned char colorTable[32768] {};
Rect scr_size { 0, 0, 639, 479 };
FpsLimiter sharedFpsLimiter;
FpsLimiter::FpsLimiter(unsigned int fps) : _fps(fps), _ticks(0) {}
void FpsLimiter::mark() {}
void FpsLimiter::throttle() const {}
void renderPresent() {}

static Window prompt {};
static std::vector<unsigned char> storage;
static std::deque<int> inputKeys;
static int glyphWidth = 9;
static unsigned windowsCreated = 0;
static unsigned draws = 0;
static std::string lastField;
static constexpr unsigned char kGuard = 0xA7;

static void checkGuards()
{
    assert(storage.front() == kGuard && storage.back() == kGuard);
}
int win_add(int x, int y, int width, int height, int, int)
{
    if (width > rectGetWidth(&scr_size) || height > rectGetHeight(&scr_size)) return -1;
    assert(width >= 160 && height > 0);
    ++windowsCreated;
    prompt = {};
    prompt.width = width;
    prompt.height = height;
    prompt.rect = { x, y, x + width - 1, y + height - 1 };
    storage.assign(width * height + 2, kGuard);
    prompt.buffer = storage.data() + 1;
    return 1;
}
void win_delete(int) { checkGuards(); }
void win_border(int) {}
void win_draw(int) {}
Window* GNW_find(int) { return &prompt; }
unsigned char* win_get_buf(int) { return prompt.buffer; }
int win_register_text_button(int, int x, int y, int, int, int, int, const char*, int)
{
    assert(x >= 0 && x < prompt.width && y >= 0 && y < prompt.height);
    return 1;
}
void GNW_win_refresh(Window*, Rect* rect, unsigned char*)
{
    assert(rect->ulx >= prompt.rect.ulx && rect->lrx <= prompt.rect.lrx);
    assert(rect->uly >= prompt.rect.uly && rect->lry <= prompt.rect.lry);
    checkGuards();
}
void draw_shaded_box(unsigned char*, int, int, int, int, int, int, int) {}
void buf_fill(unsigned char* data, int width, int height, int pitch, int)
{
    assert(width >= 0 && height >= 0);
    for (int row = 0; row < height; ++row) {
        auto* begin = data + pitch * row;
        assert(begin >= prompt.buffer && begin + width <= prompt.buffer + prompt.width * prompt.height);
        std::fill(begin, begin + width, 0);
    }
    checkGuards();
}
static int fontHeight() { return 10; }
static int fontWidth(const char* text) { return static_cast<int>(strlen(text)) * glyphWidth; }
static int fontMaximum() { return glyphWidth; }
static void drawText(unsigned char* data, const char* text, int width, int pitch, int)
{
    ++draws;
    assert(width >= 0);
    assert(data >= prompt.buffer && data + width <= prompt.buffer + prompt.width * prompt.height);
    if (data == prompt.buffer + prompt.width * 26 + 16) lastField = text;
    for (int row = 0; row < fontHeight(); ++row)
        std::fill(data + pitch * row, data + pitch * row + std::min(width, fontWidth(text)), 1);
    checkGuards();
}
text_height_func* text_height = fontHeight;
text_width_func* text_width = fontWidth;
text_max_func* text_max = fontMaximum;
text_to_buf_func* text_to_buf = drawText;
int get_input()
{
    assert(win_string_input_is_active());
    if (inputKeys.empty()) return KEY_ESCAPE;
    int key = inputKeys.front();
    inputKeys.pop_front();
    return key;
}
} // namespace fallout

int main()
{
    using namespace fallout;
    unsigned passed = 0;
    for (int width : { 640, 320, 160 }) {
        scr_size.lrx = width - 1;
        for (int limit : { 94, 64 }) {
            char value[128] {};
            std::string expected(limit, 'x');
            inputKeys.assign(expected.begin(), expected.end());
            inputKeys.push_back(KEY_BACKSPACE);
            inputKeys.push_back('Z');
            inputKeys.push_back(KEY_RETURN);
            expected.back() = 'Z';
            int result = win_get_str(value, limit, "Offer: caps [item-id quantity] (0 clears)", 80, 80);
            if (result != 0 || value != expected || win_string_input_is_active()) {
                std::fprintf(stderr, "NATIVE_STRING_PROMPT_FAIL width=%d limit=%d result=%d length=%zu\n", width, limit, result, strlen(value));
                return 1;
            }
            assert(prompt.width <= width && inputKeys.empty());
            assert(lastField.empty() || fontWidth(lastField.c_str()) <= prompt.width - 32);
            ++passed;
        }
    }
    for (int width : { 0, 159 }) {
        scr_size.lrx = width - 1;
        unsigned before = windowsCreated;
        char value[96] {};
        assert(win_get_str(value, 94, "Offer", 80, 80) == -1);
        assert(windowsCreated == before && !win_string_input_is_active());
        ++passed;
    }
    scr_size.lrx = 319;
    glyphWidth = 400;
    char value[96] {};
    inputKeys = { 'x', KEY_RETURN };
    assert(win_get_str(value, 94, "Wide glyph", 0, 0) == 0 && std::string(value) == "x");
    assert(lastField.empty());
    ++passed;
    inputKeys = { KEY_ESCAPE };
    assert(win_get_str(value, 94, "Cancel", 0, 0) == -1 && !win_string_input_is_active());
    ++passed;
    std::printf("NATIVE_STRING_PROMPT_PASS cases=%u full_input_limits=1 bounded_draws=1 narrow_screen=1 cancel=1\n", passed);
    return 0;
}
