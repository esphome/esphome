#pragma once

// lwIP hooks, included into lwIP's own C sources through ESP_IDF_LWIP_HOOK_FILENAME (see
// _limit_tcp_window() in __init__.py). Only lwIP's types may be named here.

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct pbuf;
struct tcp_hdr;
struct tcp_pcb;

uint32_t *esphome_ethernet_tcp_out_add_tcpopts(struct pbuf *p, struct tcp_hdr *hdr, const struct tcp_pcb *pcb,
                                               uint32_t *opts);

#ifdef __cplusplus
}
#endif

// Called on every TCP segment lwIP sends, after the window field is set and before the checksum
#define LWIP_HOOK_TCP_OUT_ADD_TCPOPTS(p, hdr, pcb, opts) esphome_ethernet_tcp_out_add_tcpopts(p, hdr, pcb, opts)
