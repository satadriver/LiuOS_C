#pragma once

#include "video.h"
#include "Utils.h"
#include "mouse.h"
#include "keyboard.h"
#include "task.h"
#include "math.h"
#include "window.h"
#include "guiHelper.h"
#include "cmosPeriodTimer.h"
#include "TestWindow.h"
#include "def.h"
#include "atapi.h"
#include "Explorer.h"
#include "console.h"
#include "graph.h"
#include "sound/sbPlay.h"
#include "floppy.h"
#include "menu.h"
#include "Pe.h"
#include "ProcessDos.h"
#include "ata.h"
#include "Kernel.h"
#include "mainUtils.h"
#include "paint.h"
#include "malloc.h"
#include "Thread.h"
#include "pci.h"
#include "FileBrowser.h"
#include "descriptor.h"
#include "debugger.h"
#include "gdi.h"
#include "hept.h"
#include "cmosAlarm.h"
#include "elf.h"
#include "coprocessor.h"
#include "systemservice.h"


#define ALARMER_SECOND_INTERVAL		60




extern "C" __declspec(dllexport) void __MyTestTask(unsigned int retaddr, int tid, char* filename, char* funcname, DWORD param) {
	char szout[1024];

	char cputype[1024];
	getCpuType(cputype);
	char cpuinfo[1024];
	getCpuInfo(cpuinfo);
	//__printf(szout, "CPU MODEL:%s,details:%s,SSE:%d,video height:%d,width:%d,pixel:%d\n",cputype, cpuinfo, isSSE(), gVideoHeight, gVideoWidth, gBytesPerPixel);

	//showAllPciDevs();

	__enableBreakPoint();

	enableSingleStep();

	disableSingleStep();

	enableOverflow();

	__kAddAlarmTimer(ALARMER_SECOND_INTERVAL*5, (DWORD)__doAlarmTask, 0);

	int params[16];
	
	callgateEntry((char*)params, 4);

	SysenterProc((char*)params,3);

	__yield();
	
	//runElfFunction("c:\\liunux\\test.so", "__testfunction");
	
	return;
}




extern "C" __declspec(dllexport)int __kTestWindow(unsigned int retaddr, int tid, char* filename, char* funcname, DWORD runparam) {

	char szout[1024];
	int ret = 0;
	__printf(szout, "%s task tid:%x,filename:%s,funcname:%s,param:%x\n", __FUNCTION__, tid, filename, funcname, runparam);

	LPTASKCMDPARAMS taskcmd = (LPTASKCMDPARAMS)runparam;

	WINDOWCLASS window;
	__memset((char*)&window, 0, sizeof(WINDOWCLASS));
	__strcpy(window.caption, funcname);
	initFullWindow(&window, funcname, tid,0);

	readAtapiSector((char*)FLOPPY_DMA_BUFFER, 16, 1);
	__dump((char*)FLOPPY_DMA_BUFFER, 512, 1, (unsigned char*)FLOPPY_DMA_BUFFER + 0x1000);
	__printf(szout,(char*)FLOPPY_DMA_BUFFER + 0x1000);

	while (1)
	{
		//unsigned int ck = __getchar(window.id);
		unsigned int ck = __kGetKbd(window.id);
		unsigned int asc = ck & 0xff;
		if (asc == 0x1b)
		{
			__DestroyWindow(&window);
			return 0;
		}

		MOUSEINFO mouseinfo;
		__memset((char*)&mouseinfo, 0, sizeof(MOUSEINFO));
		//retvalue = getmouse(&mouseinfo,window.id);
		ret = __kGetMouse(&mouseinfo, window.id);
		if (mouseinfo.status & 1)	//left click
		{
			if (mouseinfo.x >= window.shutdownx && mouseinfo.x <= window.shutdownx + window.capHeight)
			{
				if (mouseinfo.y >= window.shutdowny && mouseinfo.y <= window.shutdowny + window.capHeight)
				{
					__DestroyWindow(&window);
					return 0;
				}
			}
		}

		__sleep(0);
	}

	return 0;
}


void put_pixel(int x, int y, int color) {
	char * addr = (char*)(gGraphBase + x * gBytesPerPixel + y * gBytesPerLine);
	char* pixel = (char*)&color;
	for(int i = 0;i < gBytesPerPixel;i ++)
		addr[i] = pixel[i];
}

unsigned int rgb(int r, int g, int b) {
	return ( (r&0xff) << 16) + ((g&0xff) << 8) + (b&0xff);
}

// 维持每一列的当前下落 y 坐标
int y_pos[8] = { 0 };

// 简单的伪随机种子
uint32_t seed = 12345;

void matrix_rain_tiny() {
	// 假设我们用 VESA 下的 8x8 字符方块来模拟（简化为彩色小方块）
	int box_x = 20; int box_y = 20;
	int w = 8; int h = 15; // 8列，15行下落

	uint32_t bg = rgb(0, 0, 0);
	uint32_t green = rgb(0, 255, 0);
	uint32_t dark_green = rgb(0, 100, 0);

	while (0) {
		for (int col = 0; col < 8; col++) {
			// 1. 擦除最底部的尾巴（恢复背景色）
			put_pixel(box_x + col, box_y + y_pos[col], bg);
			// 擦除上一帧的亮头
			if (y_pos[col] > 0) {
				put_pixel(box_x + col, box_y + y_pos[col] - 1, dark_green);
			}

			// 2. 下落
			y_pos[col]++;
			if (y_pos[col] >= h) {
				// 触底后随机重置高度，制造错落感
				seed = seed * 1103515245 + 12345678;
				y_pos[col] = (seed >> 16) % 5;
			}

			// 3. 画新的亮头
			put_pixel(box_x + col, box_y + y_pos[col], green);
		}
		//delay(20000); // 极速下落
		//__sleep(0);
	}
}

int current_drop = 0; // 当前下落到哪一行

void hourglass_animation() {
	
	int cx = gVideoWidth / 2;
	int cy = gVideoHeight / 2;
	uint32_t bg = rgb(0, 0, 0);
	uint32_t sand = rgb(255, 200, 0); // 金黄色沙子

	int max_height = 15;
	
	while (0) {
		// 1. 清空整个小沙漏
		for (int i = -max_height; i <= max_height; i++) {
			for (int j = -max_height; j <= max_height; j++) {
				put_pixel(cx + j, cy + i, bg);
			}
		}

		// 2. 画上半部（不断减少的倒三角）
		for (int i = 0; i < max_height - current_drop; i++) {
			for (int j = -i; j <= i; j++) {
				put_pixel(cx + j, cy - max_height + i, sand);
			}
		}

		// 3. 画半空中的那一粒沙子
		if (current_drop < max_height * 2) {
			put_pixel(cx, cy - max_height + current_drop, sand);
		}

		// 4. 画下半部（不断增加的堆积）
		for (int i = 0; i < current_drop; i++) {
			if (i >= max_height) break;
			int width = (max_height - i);
			for (int j = -width; j <= width; j++) {
				put_pixel(cx + j, cy + max_height - i, sand);
			}
		}

		current_drop++;
		if (current_drop > max_height * 2) {
			current_drop = 0; // 沙漏翻转
		}
		//delay(50000);
		//__sleep(0);
	}
}


int dot_x = 5, dot_y = 5;

void tiny_crosshair() {
	int box_x = 10, box_y = gVideoHeight - 20;
	uint32_t bg = rgb(0, 0, 0);

	uint32_t seed = __krdtsc() % 0x100;

	while (0) {
		// 1. 擦除旧十字
		for (int i = -1; i <= 1; i++) {
			put_pixel(box_x + dot_x + i, box_y + dot_y, bg);
			put_pixel(box_x + dot_x, box_y + dot_y + i, bg);
		}

		// 2. 随机移动 (简单的线性同余随机数)
		seed = seed * 1103515245 + 12345;
		int dx = ((seed >> 16) % 3) - 1; // -1, 0, 1
		int dy = ((seed >> 20) % 3) - 1; // -1, 0, 1

		dot_x += dx; dot_y += dy;

		// 边界约束
		if (dot_x < 1) dot_x = 1;
		if (dot_x > 8) dot_x = 8;
		if (dot_y < 1) dot_y = 1;
		if (dot_y > 8) dot_y = 8;

		// 3. 画新十字（利用随机数的高低位决定颜色）
		uint32_t color = ((seed >> 24) & 1) ? rgb(255, 0, 0) : rgb(0, 0, 255);
		for (int i = -1; i <= 1; i++) {
			put_pixel(box_x + dot_x + i, box_y + dot_y, color);
			put_pixel(box_x + dot_x, box_y + dot_y + i, color);
		}

		//delay(100000);
		//__sleep(0);
	}
}