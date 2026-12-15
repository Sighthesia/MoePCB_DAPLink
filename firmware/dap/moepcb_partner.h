#ifndef MOEPCB_PARTNER_H
#define MOEPCB_PARTNER_H
#include <stdint.h>
#if defined(MOEPCB_NEARBY) && defined(MOEPCB_FIXED_PEER)
#error "discovery is not a partner connection"
#endif
#ifdef MOEPCB_FIXED_PEER
#define PARTNER_STR_(x) #x
#define PARTNER_STR(x) PARTNER_STR_(x)
typedef char partner_requires_six_bytes[sizeof(PARTNER_STR(MOEPCB_FIXED_PEER)) == 18 ? 1 : -1];
/* Public address in WCH byte order, same order as config.MacAddr.
 * Selection only: this is not bonding and grants no tool access. */
#if MOEPCB_FIXED_PEER == 0 || MOEPCB_FIXED_PEER >= 0xffffffffffffULL || MOEPCB_FIXED_PEER == 0x0123456789abULL
#error "invalid partner identity"
#endif
static inline uint8_t MoEPCB_PartnerMatches(uint8_t type, const uint8_t *mac)
{
    if (type || !mac) return 0;
    for (unsigned i = 0; i < 6; ++i)
        if (mac[i] != (uint8_t)(MOEPCB_FIXED_PEER >> (8*(5-i)))) return 0;
    return 1;
}
uint8_t MoEPCB_PartnerConnected(void);
#endif
#endif
