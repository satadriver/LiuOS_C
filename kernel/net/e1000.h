#pragma once

#include "../task.h"
#include "../process.h"
#include "../apic.h"

void test_send_arp();

void e1000_send_packet(uint8_t* data, uint16_t len);

int e1000_init();

void e1000_handler(void);

//void __declspec(naked) NetcardInterruptProc(LIGHT_ENVIRONMENT* stack);