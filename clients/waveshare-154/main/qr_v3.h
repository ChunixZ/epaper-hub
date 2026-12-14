#pragma once
#include <stdbool.h>
#include <stdint.h>

// Compact QR Code Version 3-L (29x29 modules, supports up to 53 bytes e.g. URLs & WiFi QR)
// Returns true on success; modules stored in out_29x29[y * 29 + x] (1 = dark module).
bool qr_v3_encode(const char *text, uint8_t out_29x29[29 * 29]);
