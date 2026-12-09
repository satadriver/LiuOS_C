#pragma once


#include "def.h"

void hourglass_animation();

void tiny_crosshair();

void matrix_rain_tiny();

extern "C" __declspec(dllexport) void __MyTestTask(unsigned int retaddr, int tid, char* filename, char* funcname, DWORD param);

extern "C" __declspec(dllexport)int __kTestWindow(unsigned int retaddr, int tid, char* filename, char* funcname, DWORD runparam);

