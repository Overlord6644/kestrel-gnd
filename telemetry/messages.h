/* A copy: the original is shared/messages.h in the wyvern repository. */
/* The MAVLink messages we send or read. Ours (47010..) are defined in wyvern.xml.
 * CRC is the checksum seed every message has, from its field list. */
#ifndef WYVERN_MESSAGES_H
#define WYVERN_MESSAGES_H

/*        name                    id     crc */
#define MAV_MESSAGES(X) \
	X(HEARTBEAT,               0,    50) \
	X(SYS_STATUS,              1,   124) \
	X(SYSTEM_TIME,             2,   137) \
	X(PARAM_REQUEST_READ,     20,   214) \
	X(PARAM_REQUEST_LIST,     21,   159) \
	X(PARAM_VALUE,            22,   220) \
	X(PARAM_SET,              23,   168) \
	X(GPS_RAW_INT,            24,    24) \
	X(RAW_IMU,                27,   144) \
	X(ATTITUDE,               30,    39) \
	X(GLOBAL_POSITION_INT,    33,   104) \
	X(RC_CHANNELS_RAW,        35,   244) \
	X(RC_CHANNELS,            65,   118) \
	X(VFR_HUD,                74,    20) \
	X(COMMAND_LONG,           76,   152) \
	X(COMMAND_ACK,            77,   143) \
	X(BATTERY_STATUS,        147,   154) \
	X(AUTOPILOT_VERSION,     148,   178) \
	X(HOME_POSITION,         242,   104) \
	X(STATUSTEXT,            253,    83) \
	X(WYVERN_CRAFT,        47010,   83) \
	X(WYVERN_AIR,          47011,   253) \
	X(WYVERN_BOXES,        47012,   28) \
	X(WYVERN_LINK,         47013,   2)

enum {
#define X(name, id, crc) MSG_##name = id,
	MAV_MESSAGES(X)
#undef X
};

#define MAV_COMP_AUTOPILOT 1
#define MAV_COMP_CAMERA_UNIT 191   /* wyvern-air itself */
#define MAV_COMP_VRX 192           /* wyvern-gnd */
#define BOXES_PER_MESSAGE 20
#endif
