#ifndef CANVAS_PROTOCOL_H
#define CANVAS_PROTOCOL_H
#include <stddef.h>
#include <stdint.h>

enum { SIDE=100, CANVAS_SIZE=SIDE*SIDE, HEADER_SIZE=12, MAGIC=0x5043, TIMEOUT_MS=3000 };
enum { SET_PIXEL=1, GET_CANVAS, ACK, ERROR };
enum { OK=0, CRC_ERROR=1, PARAM_ERROR=2 };
enum { IO_ERROR=-1, TIMEOUT=-2, CLOSED=-3, BAD_FRAME=-4, REJECTED=-5 };
enum { WHITE, BLACK, RED, ORANGE, YELLOW, GREEN, BLUE, PURPLE };
typedef struct {
    uint8_t opcode, status;
    uint32_t length;
    uint8_t body[CANVAS_SIZE];
} packet_t;
uint32_t canvas_crc32(const void *data, size_t length);
int connect_server(const char *ip, int port);
int send_set_pixel(int fd, uint8_t x, uint8_t y, uint8_t color);
int send_get_canvas(int fd, uint8_t canvas[SIDE][SIDE]);
int recv_packet(int fd, packet_t *out);
int send_packet(int fd, const packet_t *packet);
void disconnect_server(int fd);
/* recv_request: 0 = valid. REJECTED = complete invalid request,
   send ERROR using *status. Other negative values require closing fd. */
int recv_request(int fd, packet_t *out, uint8_t *status);
/* Valid immediately after a drawing call returns REJECTED, on the same thread. */
uint8_t canvas_last_status(void);
#endif
