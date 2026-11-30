#include "can.h"


static void decodeGenStatus1(const unsigned char *buf, EngineData *engData){
    // Decode engine RPM
    // uint16_t rpmInt = buf[1] << 8 | buf[2];
    engData->rpm = ((uint16_t)buf[1] << 8 | buf[2]) * 0.25;
}

static void decodeVehicleSpeedAndDistance(const unsigned char *buf, EngineData *engData){
    // Decode vehicle speed
    engData->kph = ((buf[0] & 0x7F) << 8 | buf[1]) * 0.015625;
    engData->mph = engData->kph * 0.6213712;
}

static void decodeEngGenStat4(const unsigned char *buf, EngineData *engData){

    // Decode engine coolant temp, degC
    engData->t_cool = buf[2] - 40;
}

static void decodeEngGenStat5(const unsigned char *buf, EngineData *engData){
    // Decode engine oil pressure
    engData->p_oil_kpa = buf[2] * 4;
    engData->p_oil_psi = buf[2] * 0.580152;
    engData->cel_on    = (buf[6] & 0x4) >> 2;
}

static bool can_wait_for_mode(mcp2518fd &can, byte mode){
    // Mode changes wait for the bus to go idle, so poll for a while
    for(uint8_t i = 0; i < CAN_MODE_POLL_TRIES; i++){
        if(can.getMode() == mode){
            return true;
        }
        delay(CAN_MODE_POLL_MS);
    }
    return false;
}

bool can_init(mcp2518fd &can){
    // Call from setup(), before timer0_init(): uses delay().
    // begin() always returns CAN_OK, so success is judged by the chip reaching Normal
    // CAN 2.0 mode. A dead or unpowered chip reads back as 0x00 or 0xFF, which decode to
    // other modes.
    can.begin(CAN20_500KBPS);

    // The MCP2517FD has 32 filter/mask pairs. begin() disables all but filter 0, which
    // it leaves accepting every frame. Each filter here matches one standard ID exactly,
    // and all of them feed the single RX FIFO (MCP2518FD_RX_FIFO_DEPTH frames deep).
    // To add an RX message, add a filter here and a case in handle_received_message().
    // init_Filt_Mask() drops to configuration mode and requests the old mode back.
    can.init_Filt_Mask(0, 0, ID_ENGINE_GENERAL_STATUS_1,    CAN_STD_ID_MASK);
    can.init_Filt_Mask(1, 0, ID_VEHICLE_SPEED_AND_DISTANCE, CAN_STD_ID_MASK);
    can.init_Filt_Mask(2, 0, ID_ENGINE_GENERAL_STATUS_4,    CAN_STD_ID_MASK);
    can.init_Filt_Mask(3, 0, ID_ENGINE_GENERAL_STATUS_5,    CAN_STD_ID_MASK);

    return can_wait_for_mode(can, CAN_CLASSIC_MODE);
}

void service_can_rx(mcp2518fd &can, EngineData *engData, uint8_t max_frames){
    // Read frames from the MCP2517FD RX FIFO and decode them into engData.
    // The FIFO holds MCP2518FD_RX_FIFO_DEPTH frames, so reading once per main tick is enough.
    // max_frames bounds the time spent here; frames left over are read next tick.
    // readMsgBuf() returns CAN_NOMSG once the FIFO is empty (local lib patch).
    unsigned char len;
    unsigned char buf[CAN20_MAX_DATA_BYTES];

    for(uint8_t i = 0; i < max_frames; i++){
        if(can.readMsgBuf(&len, buf) != CAN_OK){
            break;
        }
        if(can.isRemoteRequest()){
            continue;   // Remote frames carry no data
        }
        handle_received_message(can.getCanId(), buf, len, engData);
    }
}

void handle_received_message(
    const unsigned long canId,
    const unsigned char *buf,
    const unsigned char len,
    EngineData *engData){
 
      // Decode the correct message. Frames too short for the bytes a decoder reads are
      // skipped, so a malformed frame can't decode stale buffer contents.
      switch(canId){
        case ID_ENGINE_GENERAL_STATUS_1:     
            if(len >= LEN_ENGINE_GENERAL_STATUS_1){ decodeGenStatus1(buf, engData); }
            break;

        case ID_VEHICLE_SPEED_AND_DISTANCE:
            if(len >= LEN_VEHICLE_SPEED_AND_DISTANCE){ decodeVehicleSpeedAndDistance(buf, engData); }
            break;

        case ID_ENGINE_GENERAL_STATUS_4:
            if(len >= LEN_ENGINE_GENERAL_STATUS_4){ decodeEngGenStat4(buf, engData); }
            break;

        case ID_ENGINE_GENERAL_STATUS_5: 
            if(len >= LEN_ENGINE_GENERAL_STATUS_5){ decodeEngGenStat5(buf, engData); }
            break;

        }   
}




static uint8_t scale_to_u8(float value, float scale){
    // Convert a physical value to a rounded uint8 count, saturating at 0 and 255
    float counts = value / scale + 0.5;
    if (counts <= 0)   return 0;
    if (counts >= UINT8_MAX) return UINT8_MAX;
    return (uint8_t)counts;
}

void send_gaugedriver_status(mcp2518fd &can, const EngineData *engData){
    // Pack and transmit gaugedriver_status. Layout must match dbc/gaugeDriver.dbc
    //   byte 0: v_bus     (GD_SCALE_V_BUS)
    //   byte 1: fuel_gal  (GD_SCALE_FUEL_GAL)
    //   byte 2: fuel_pct  (GD_SCALE_FUEL_PCT)
    //   byte 3: bit GD_BIT_AC_REQ = AC_req, bit GD_BIT_CEL = CEL
    unsigned char txBuf[DLC_GAUGEDRIVER];

    txBuf[0] = scale_to_u8(engData->v_bus,       GD_SCALE_V_BUS);
    txBuf[1] = scale_to_u8(engData->gas_gallons, GD_SCALE_FUEL_GAL);
    txBuf[2] = scale_to_u8(engData->gas_perc,    GD_SCALE_FUEL_PCT);
    txBuf[3] = (engData->AC_req << GD_BIT_AC_REQ) | (engData->CEL << GD_BIT_CEL);

    can.sendMsgBuf(ID_GAUGEDRIVER, 0, 0, DLC_GAUGEDRIVER, txBuf);
}


#ifdef AC_COMPRESSOR_ENABLE
void send_platform_gen_status(mcp2518fd &can, const EngineData *engData){
    // Pack and transmit platform_general_status (0x1F1). Impersonates the BCM so the
    // ECM will run the AC compressor. Unlisted signals are sent as 0, same as
    // test_scripts/ac_compressor_cycle.py.
    //   system_power_mode    = Run
    //   ac_comp_mode_request = Engage if AC_req, else Disengage
    //   ac_comp_sys_vda      = Available
    //   ac_comp_norm_load_validity = Valid, ac_comp_normalized_load = 0
    unsigned char txBuf[DLC_PLATFORM_GEN_STATUS] = {0};
    uint8_t modeReq = engData->AC_req ? AC_MODE_ENGAGE : AC_MODE_DISENGAGE;

    txBuf[PGS_BYTE_PWR_MODE] = PWR_MODE_RUN << PGS_SHIFT_PWR_MODE;
    txBuf[PGS_BYTE_AC]       = (modeReq          << PGS_SHIFT_AC_MODE_REQ)
                             | (AC_VDA_AVAILABLE << PGS_SHIFT_AC_VDA);

    can.sendMsgBuf(ID_PLATFORM_GEN_STATUS, 0, 0, DLC_PLATFORM_GEN_STATUS, txBuf);
}

void send_platform_cfg_data(mcp2518fd &can){
    // Pack and transmit platform_configuration_data (0x4E9). Only the compressor type
    // is set. Unlisted signals are sent as 0, same as the Python reference.
    unsigned char txBuf[DLC_PLATFORM_CFG_DATA] = {0};

    txBuf[PCD_BYTE_AC_COMP_TYPE] = AC_COMP_TYPE_FIXED_CLUTCHED << PCD_SHIFT_AC_COMP_TYPE;

    can.sendMsgBuf(ID_PLATFORM_CFG_DATA, 0, 0, DLC_PLATFORM_CFG_DATA, txBuf);
}
#endif
