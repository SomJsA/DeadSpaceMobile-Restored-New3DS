/* Link-only probe: no synthesized draw, no guest, no gfx/service calls. */
#include <3ds.h>
#include "gb_arm.h"

#if !defined(__ARM_ARCH_6K__) || !defined(__ARM_PCS_VFP) || !defined(__3DS__)
#error Expected ARMv6K with hard-float PCS
#endif
_Static_assert(sizeof(void *)==4 && sizeof(size_t)==4,"32-bit pointers/size_t");
_Static_assert(sizeof(float)==4 && sizeof(GBenum)==4,"fixed guest-facing scalar widths");
_Static_assert(sizeof(GbResult)==2,"devkitARM short-enum ABI; compile all bridge TUs consistently");
_Static_assert(GB_PIXELS_BYTES==384000,"portrait RGBA8 profile");

/* The compile-only target checks the ABI and reserves space for the adapter. */
GbArm arm_link_storage;
int main(void) { return sizeof(arm_link_storage)>1024u*1024u; }
