// esp32-S3-ws4-shelly-cp v0.3.0: just enough of Arduino and FreeRTOS to compile the UI on a PC
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <math.h>
#include <time.h>
#include <strings.h>
#include <ctype.h>
size_t strlcpy(char *, const char *, size_t);
size_t strlcat(char *, const char *, size_t);
unsigned long millis();
void delay(unsigned long);
typedef void *SemaphoreHandle_t;
typedef void *TaskHandle_t;
