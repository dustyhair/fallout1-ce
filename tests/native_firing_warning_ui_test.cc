// Use the actual tooltip and GNW window creation, including its texture RNG.
#include "game/gmouse.cc"
#include "plib/gnw/gnw.cc"

#include <cassert>
#include <cstdlib>
#include <cstring>
#include <string>

namespace fallout {
Rect scr_size { 0, 0, 639, 479 };
unsigned char colorTable[32768] {};
static int currentFont = 100;
static unsigned textDraws = 0;
static std::string drawnText;
static void drawText(unsigned char* dest, const char* text, int width, int pitch, int color)
{
    ++textDraws;
    drawnText = text;
    assert(width == static_cast<int>(drawnText.size()) * 6);
    for (int y = 0; y < 10; ++y) std::memset(dest + y * pitch, color, width);
}
static int fontWidth(const char* text) { return static_cast<int>(std::strlen(text)) * 6; }
static int fontHeight() { return 10; }
text_to_buf_func* text_to_buf = drawText;
text_width_func* text_width = fontWidth;
text_mono_width_func* text_mono_width = fontWidth;
text_height_func* text_height = fontHeight;
int text_curr() { return currentFont; }
void text_font(int font) { currentFont = font; }
void* mem_malloc(size_t size) { return std::malloc(size); }
void mem_free(void* ptr) { std::free(ptr); }
void GNW_delete_button(Button*) { assert(false); }
void GNW_button_refresh(Window*, Rect*) {}
bool mouse_hidden() { return true; }
bool mouse_in(int, int, int, int) { return false; }
void mouse_show() {}
void mouse_get_rect(Rect*) {}
static void blit(unsigned char*, unsigned int, unsigned int, unsigned int, unsigned int,
    unsigned int, unsigned int, unsigned int, unsigned int) {}
ScreenBlitFunc* scr_blit = blit;
} // namespace fallout

int main()
{
    using namespace fallout;
    GNW_win_init_flag = true;
    std::fill(std::begin(window_index), std::end(window_index), -1);
    Window desktop {};
    desktop.rect = scr_size;
    window[0] = &desktop;
    window_index[0] = 0;
    num_windows = 1;
    colorTable[32747] = 200;
    constexpr unsigned seed = 12345;
    std::srand(seed);
    const int expectedNext = std::rand();
    std::srand(seed);
    for (unsigned player = 1; player <= 4; ++player) {
        for (auto point : { std::pair<int, int> { 0, 0 }, { 320, 200 }, { 639, 379 } }) {
            gmouse_shot_warning(player, point.first, point.second);
            assert(gmouse_shot_warning_win != -1);
            const int id = gmouse_shot_warning_win;
            Window* warning = GNW_find(id);
            assert(warning != nullptr && currentFont == 100);
            assert(warning->tx == 0 && warning->ty == 0);
            assert((warning->flags & WINDOW_MODAL) == 0);
            assert(drawnText == "P" + std::to_string(player) + " in line of fire");
            assert(warning->width == fontWidth(drawnText.c_str()) + 8);
            assert(warning->height == fontHeight() + 8);
            assert(warning->rect.ulx >= 0 && warning->rect.lrx <= 639);
            assert(warning->rect.uly >= 0 && warning->rect.lry < 380);
            assert(point.second < warning->rect.uly || point.second > warning->rect.lry);
            unsigned before = textDraws;
            for (int tick = 0; tick < 100; ++tick)
                gmouse_shot_warning(player, point.first, point.second);
            assert(textDraws == before && gmouse_shot_warning_win == id && num_windows == 2);
            gmouse_shot_warning(0);
            assert(gmouse_shot_warning_win == -1 && num_windows == 1);
            gmouse_shot_warning(0);
        }
    }
    assert(std::rand() == expectedNext); // Actual tooltip create/draw/delete consumes none.
    std::srand(seed);
    std::rand();
    std::rand();
    const int expectedDefaultNext = std::rand();
    std::srand(seed);
    int ordinary = win_add(10, 10, 10, 10, 0, WINDOW_HIDDEN);
    assert(ordinary != -1 && std::rand() == expectedDefaultNext);
    win_delete(ordinary); // Existing window creation still consumes two draws.
    GNW_rect_exit();
    std::printf("NATIVE_FIRING_WARNING_UI_PASS player_labels=4 edge_positions=3 no_flicker=1 std_rand_unchanged=1 default_windows_unchanged=1\n");
}
