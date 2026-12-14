#ifndef CLIENT_NETWORK_H
#define CLIENT_NETWORK_H

#include <stdbool.h>
#include <stdint.h>

enum { CANVAS_SIDE = 100 };
enum Connection { OFFLINE, CONNECTING, CONNECTED, RECONNECTING };

bool network_start(const char *ip, int port);
void network_stop(void);
enum Connection network_snapshot(uint8_t pixels[CANVAS_SIDE][CANVAS_SIDE], const char **notice);
void network_paint(uint8_t x, uint8_t y, uint8_t color);

#endif
