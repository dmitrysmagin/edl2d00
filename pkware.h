#pragma once
#include <stdint.h>
#include <stddef.h>

#define PKWARE_SEGMENT_SIZE 0xFF00
#define PKWARE_NUM_SEGMENTS 3
#define PKWARE_EXPECTED_OUTPUT (PKWARE_SEGMENT_SIZE * PKWARE_NUM_SEGMENTS) /* 0x2FD00 */

/* Decompress a PKWARE DCL imploded stream (binary mode, 4KB dict).
   Input: first 2 bytes = header (00=bin, 06=dict6), then compressed bitstream.
   Returns 0 on success, nonzero on error. */
int pkware_explode(const uint8_t* input, size_t input_size,
                   uint8_t* output, size_t* output_size);

/* Unpack an entire .EDL file into 3 raw segments.
   Output buffer must be at least PKWARE_EXPECTED_OUTPUT bytes.
   Returns 0 on success, nonzero on error. */
int edl_unpack(const uint8_t* edl_data, size_t edl_size,
               uint8_t* seg1, uint8_t* seg2, uint8_t* seg3);
