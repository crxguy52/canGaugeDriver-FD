#pragma once
#include "Arduino.h"
#include "hwdefs.h"
#include "typedefs.h"
#include "limits.h"
#include "timers.h"

#include "Longan_CANFD/src/mcp2518fd_can.h"

// Start the MCP2517FD (500 kbps, Normal CAN 2.0 mode) and set up the RX filters.
// Returns false if the chip didn't reach Normal CAN 2.0 mode. Uses delay(): setup() only.
bool can_init(mcp2518fd &can);
void send_gaugedriver_status(mcp2518fd &can, const EngineData *engData);
#ifdef AC_COMPRESSOR_ENABLE
void send_platform_gen_status(mcp2518fd &can, const EngineData *engData);
void send_platform_cfg_data(mcp2518fd &can);
#endif
// Read up to max_frames frames from the MCP2517FD RX FIFO and decode them into engData.
// Stops early when the FIFO is empty.
void service_can_rx(mcp2518fd &can, EngineData *engData, uint8_t max_frames);
void handle_received_message(const unsigned long canId, const unsigned char *buf, const unsigned char len, EngineData *engData);
