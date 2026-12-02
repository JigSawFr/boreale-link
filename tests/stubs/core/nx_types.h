// Stands in for boreale-kit's core/nx_types.h (libnx's integer types and Result) so the agent's
// IPC code builds on the host: the kit is not in this repository.
#pragma once
#include <stdint.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;
typedef u32 Result;
