/**
 * @file commands.h
 * @brief Parse JSON commands received on <prefix>/<dev>/cmd.
 *
 * Examples:
 *   {"ota":"https://example.com/vibesentinel.bin"}
 *   {"recommission":true}
 *   {"demo_fault":"bearing","severity":0.4}      (demo mode only)
 */
#pragma once

void commands_handle(const char *data, int len);
