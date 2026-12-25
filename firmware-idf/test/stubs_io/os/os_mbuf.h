#pragma once
/* Flat stand-in for a NimBLE mbuf chain. */
#include <stdint.h>
#include <string.h>
#define STUB_MBUF_SIZE 1024
struct os_mbuf {
    uint16_t len;
    uint8_t data[STUB_MBUF_SIZE];
};
static inline int os_mbuf_append(struct os_mbuf *om, const void *src, uint16_t len)
{
    if (om->len + len > STUB_MBUF_SIZE) return 1;
    memcpy(om->data + om->len, src, len);
    om->len = (uint16_t)(om->len + len);
    return 0;
}
static inline int os_mbuf_copydata(const struct os_mbuf *om, int off, int len, void *dst)
{
    if (off + len > om->len) return -1;
    memcpy(dst, om->data + off, (size_t)len);
    return 0;
}
#define OS_MBUF_PKTLEN(om) ((om)->len)
