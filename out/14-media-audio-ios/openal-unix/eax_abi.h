// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 14 round 6 item 12: the layout of each EAX property value, as a Windows program passes it
// and as OpenAL Soft built for iOS arm64 reads it. Plain C, no Wine headers (host-tested).
//
// OpenAL Soft's EAX structures (al/eax/api.h) use `long` and `unsigned long`: 4 bytes on Windows
// (LLP64, also for 64-bit programs), 8 bytes on iOS (LP64). So every value with such a field has
// another size and layout in our OpenAL Soft than the program's, and OpenAL Soft refuses the
// program's size ("Property buffer too small"). The layouts below are field strings:
//   l long, u unsigned long (4 bytes on Windows, 8 aligned to 8 on iOS)
//   f float (4), g GUID (16, 4-aligned), v vector of 3 floats (12)
// Property ids follow OpenAL Soft's 1.24.3 api.h enums; the effect-property layouts depend on
// the effect loaded in the slot (EAX 4 and 5), the listener sets of EAX 1-3 are reverb.

#ifndef EAX_ABI_H
#define EAX_ABI_H

#include <stddef.h>
#include <stdint.h>

enum eax_set_kind { EAXK_UNKNOWN, EAXK_CONTEXT, EAXK_FXSLOT, EAXK_SOURCE, EAXK_LISTENER };

struct eax_set
{
    enum eax_set_kind kind;
    int version;               /* 1-5 */
    int slot;                  /* FX slot 0-3 (EAXK_FXSLOT) */
    const char *name;          /* e.g. "EAXPROPERTYID_EAX50_FXSlot0" */
};

/* the property set of a GUID (16 bytes as in memory); kind EAXK_UNKNOWN when not an EAX one */
struct eax_set eax_classify( const uint8_t guid[16] );
/* the name of a loaded-effect GUID ("EAX_REVERB_EFFECT" ...), NULL when unknown */
const char *eax_effect_name( const uint8_t guid[16] );

#define EAX_FXSLOT_NONE 0x10000u
#define EAX_FXSLOT_LOADEFFECT 0x10002u
#define EAX_DEFERRED 0x80000000u

/* The layout of a property's value: NULL when it has none or isn't known (passed unchanged).
 * effect: for an EAX 4/5 slot's effect property, the GUID of the effect loaded there (NULL when
 * unknown). *array: the value is an array of the layout (sends, speaker levels, slot ids). */
const char *eax_layout( const struct eax_set *set, uint32_t property, const uint8_t *effect, int *array );
/* a layout's size: Windows (lp64 0) or iOS (lp64 1) */
size_t eax_layout_size( const char *layout, int lp64 );
/* whether the two sizes differ (a layout with a long or unsigned long) */
int eax_layout_differs( const char *layout );

/* `count` elements: Windows to iOS (longs sign-extended, unsigned longs zero-extended) and back
 * (truncated to 32 bits). The destination holds count * the layout's size on its side. */
void eax_to_native( const char *layout, const uint8_t *win, size_t count, uint8_t *native );
void eax_to_windows( const char *layout, const uint8_t *native, size_t count, uint8_t *win );

#endif /* EAX_ABI_H */
