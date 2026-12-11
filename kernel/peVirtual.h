#pragma once

#ifndef PEVIRTUAL_H_H_H
#define PEVIRTUAL_H_H_H

#include "def.h"
#include "Pe.h"

DWORD memLoadDllV(char* filedata, int size, char* addr, DWORD vaddr, DWORD * cr3);

int setImageBaseV(char* chBaseAddress,DWORD v);

bool relocTableV(char* chBaseAddress,DWORD v);

DWORD getAddrFromNameV(DWORD module, const char * funname,DWORD v);

DWORD getAddrFromOrdV(DWORD module, DWORD ord,DWORD v);


#endif


