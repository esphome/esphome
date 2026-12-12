#pragma once
#include <cstddef>
#include <cstdint>
extern "C" volatile uint32_t g_alloc_count;
uint32_t probe_free_heap();
uint32_t probe_sys_min_heap();
uint32_t probe_largest_block();
uint32_t probe_min_stack();
