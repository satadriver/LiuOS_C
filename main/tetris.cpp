#include <stdint.h>
#include "def.h"
#include "tetris.h"
#include "window.h"
#include "Utils.h"
#include "video.h"
#include "memory.h"
#include "guiHelper.h"
#include "math.h"
#include "mouse.h"
#include "keyboard.h"

static inline uint32_t __rgb(int r, int g, int b) {
    return (r << 16) | (g << 8) | b;
}

void __put_pixel(int x, int y, uint32_t color) {
    int bpp = GetBytesPerPixel();
    char* base = GetGraphBase();
    int pitch = GetBytesPerLine();
    if (x < 0 || x >= GetVideoWidth() || y < 0 || y >= GetVideoHeight()) return;
    uint8_t* ptr = (uint8_t*)base + (y * pitch) + (x * bpp);
    if (bpp == 4) *(uint32_t*)ptr = color;
    else if (bpp == 3) {
        ptr[0] = (uint8_t)(color & 0xFF);
        ptr[1] = (uint8_t)((color >> 8) & 0xFF);
        ptr[2] = (uint8_t)((color >> 16) & 0xFF);
    }
}

void __fill_rect(int x, int y, int w, int h, uint32_t color) {
    for (int i = 0; i < h; i++)
        for (int j = 0; j < w; j++)
            __put_pixel(x + j, y + i, color);
}

#define __BOARD_W 10
#define __BOARD_H 20
#define __BLOCK_SIZE 20

const uint8_t __TETROMINOES[7][4][4] = {
    {{0,0,0,0}, {1,1,1,1}, {0,0,0,0}, {0,0,0,0}},
    {{0,0,0,0}, {0,1,1,0}, {0,1,1,0}, {0,0,0,0}},
    {{0,0,0,0}, {0,1,0,0}, {1,1,1,0}, {0,0,0,0}},
    {{0,0,0,0}, {1,1,0,0}, {0,1,1,0}, {0,0,0,0}},
    {{0,0,0,0}, {0,1,1,0}, {1,1,0,0}, {0,0,0,0}},
    {{0,0,0,0}, {1,0,0,0}, {1,1,1,0}, {0,0,0,0}},
    {{0,0,0,0}, {0,0,1,0}, {1,1,1,0}, {0,0,0,0}}
};

const uint32_t __COLORS[8] = {
    0x000000, __rgb(0, 255, 255), __rgb(255, 255, 0), __rgb(128, 0, 128),
    __rgb(0, 255, 0), __rgb(255, 0, 0), __rgb(0, 0, 255), __rgb(255, 165, 0)
};

uint8_t __board[__BOARD_H][__BOARD_W];
int __cur_x, __cur_y, __cur_piece, __cur_rot;
uint32_t __seed = 12345;

int __rand() {
    __seed = __seed * 1103515245 + 12345;
    return (__seed >> 16) & 0x7FFF;
}

// 全局坐标，避免重绘时跳动
int __start_x = 100;
int __start_y = 100;

void __init_tetris() {
    __memset((char*)__board, 0, sizeof(__board));
    __cur_x = __BOARD_W / 2 - 2;
    __cur_y = 0;
    __cur_piece = __rand() % 7;
    __cur_rot = 0;
}

int __check_collision(int x, int y, int piece, int rot) {
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            if (__TETROMINOES[piece][(rot + i) % 4][j]) {
                int bx = x + j;
                int by = y + i;
                if (bx < 0 || bx >= __BOARD_W || by >= __BOARD_H) return 1;
                if (by >= 0 && __board[by][bx]) return 1;
            }
        }
    }
    return 0;
}

void __lock_piece() {
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            if (__TETROMINOES[__cur_piece][(__cur_rot + i) % 4][j])
                __board[__cur_y + i][__cur_x + j] = __cur_piece + 1;
}

void __clear_lines() {
    for (int i = __BOARD_H - 1; i >= 0; i--) {
        int full = 1;
        for (int j = 0; j < __BOARD_W; j++) if (__board[i][j] == 0) { full = 0; break; }
        if (full) {
            for (int k = i; k > 0; k--) __memcpy((char*)__board[k], (char*)__board[k - 1], __BOARD_W);
            __memset((char*)__board[0], 0, __BOARD_W);
            i++;
        }
    }
}

void __spawn_piece() {
    __cur_piece = __rand() % 7;
    __cur_rot = 0;
    __cur_x = __BOARD_W / 2 - 2;
    __cur_y = 0;
}

// 每次全量重绘整个面板，避免局部擦除产生的撕裂
void __draw_full_board() {
    // 1. 画白边和黑底
    __fill_rect(__start_x - 2, __start_y - 2, __BOARD_W * __BLOCK_SIZE + 4, __BOARD_H * __BLOCK_SIZE + 4, __rgb(255, 255, 255));
    __fill_rect(__start_x, __start_y, __BOARD_W * __BLOCK_SIZE, __BOARD_H * __BLOCK_SIZE, __rgb(0, 0, 0));

    // 2. 画已经固定的方块
    for (int i = 0; i < __BOARD_H; i++) {
        for (int j = 0; j < __BOARD_W; j++) {
            if (__board[i][j]) {
                __fill_rect(__start_x + j * __BLOCK_SIZE + 1, __start_y + i * __BLOCK_SIZE + 1,
                    __BLOCK_SIZE - 2, __BLOCK_SIZE - 2, __COLORS[__board[i][j]]);
            }
        }
    }

    // 3. 画当前下落的方块
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            if (__TETROMINOES[__cur_piece][(__cur_rot + i) % 4][j]) {
                int py = __cur_y + i, px = __cur_x + j;
                if (py >= 0) {
                    __fill_rect(__start_x + px * __BLOCK_SIZE + 1, __start_y + py * __BLOCK_SIZE + 1,
                        __BLOCK_SIZE - 2, __BLOCK_SIZE - 2, __COLORS[__cur_piece + 1]);
                }
            }
        }
    }
}

extern "C" __declspec(dllexport) int tetris_entry(unsigned int retaddr, int tid, char* filename, char* funcname, DWORD runparam)
{
    WINDOWCLASS window;
    __memset((char*)&window, 0, sizeof(WINDOWCLASS));
    __strcpy(window.caption, funcname);
    initFullWindow(&window, funcname, tid, 0);

    __init_tetris();
    __spawn_piece();

    uint32_t tick = 0;

    while (1) {
        // 1. 键盘输入
        unsigned int c = __kGetKbd(window.id);
        if (c > 0 && c != 0xFF) {
            unsigned int asc = c & 0xff;
            if (asc == 0x1B) break;
            if (asc == 'w' || asc == 'W' || asc == 0x48) c = 0x48;
            else if (asc == 's' || asc == 'S' || asc == 0x50) c = 0x50;
            else if (asc == 'a' || asc == 'A' || asc == 0x4B) c = 0x4B;
            else if (asc == 'd' || asc == 'D' || asc == 0x4D) c = 0x4D;
            else c = 0;

            if (c != 0) {
                switch (c) {
                case 0x4B: if (!__check_collision(__cur_x - 1, __cur_y, __cur_piece, __cur_rot)) __cur_x--; break;
                case 0x4D: if (!__check_collision(__cur_x + 1, __cur_y, __cur_piece, __cur_rot)) __cur_x++; break;
                case 0x48: if (!__check_collision(__cur_x, __cur_y, __cur_piece, __cur_rot + 1)) __cur_rot = (__cur_rot + 1) % 4; break;
                case 0x50: if (!__check_collision(__cur_x, __cur_y + 1, __cur_piece, __cur_rot)) __cur_y++; break;
                }
            }
        }

        // 2. 鼠标退出处理
        MOUSEINFO mouseinfo;
        __memset((char*)&mouseinfo, 0, sizeof(MOUSEINFO));
        __kGetMouse(&mouseinfo, window.id);
        if (mouseinfo.status & 1) {
            if (mouseinfo.x >= window.shutdownx && mouseinfo.x <= window.shutdownx + window.capHeight &&
                mouseinfo.y >= window.shutdowny && mouseinfo.y <= window.shutdowny + window.capHeight) {
                break;
            }
        }

        // 3. 自动下落逻辑
        tick++;
        if (tick > 50000) {
            tick = 0;
            if (!__check_collision(__cur_x, __cur_y + 1, __cur_piece, __cur_rot)) {
                __cur_y++;
            }
            else {
                __lock_piece();
                __clear_lines();
                __spawn_piece();
            }
        }

        // 4. 全量绘制一帧
        __draw_full_board();

        // 5. 硬件休眠，将 CPU 让给其他任务，防止疯狂刷屏
        __sleep_delay(0);
    }

    __DestroyWindow(&window);
    return 0;
}