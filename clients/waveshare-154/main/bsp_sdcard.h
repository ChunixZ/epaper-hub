#pragma once
#include <stdbool.h>

bool bsp_sdcard_mount(void);
void bsp_sdcard_unmount(void);
bool bsp_sdcard_is_mounted(void);
