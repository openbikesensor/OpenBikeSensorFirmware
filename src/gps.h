/*
 * Copyright (C) 2019-2021 OpenBikeSensor Contributors
 * Contact: https://openbikesensor.org
 *
 * This file is part of the OpenBikeSensor firmware.
 *
 * The OpenBikeSensor firmware is free software: you can
 * redistribute it and/or modify it under the terms of the GNU
 * Lesser General Public License as published by the Free Software
 * Foundation, either version 3 of the License, or (at your option)
 * any later version.
 *
 * OpenBikeSensor firmware is distributed in the hope that
 * it will be useful, but WITHOUT ANY WARRANTY; without even the
 * implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR
 * PURPOSE.  See the GNU Lesser General Public License for more
 * details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with the OpenBikeSensor firmware.  If not,
 * see <http://www.gnu.org/licenses/>.
 */

#ifndef OBS_GPS_H
#define OBS_GPS_H

#include <Arduino.h>
#include "utils/gpsUart.h"
#include <array>
#include <cstddef>
#include "utils/alpdata.h"
#include "config.h" // PrivacyArea
#include "displays.h"
#include "gpsrecord.h"
#include "variant.h"

// Connects both UARTs together to directly talkt to the GPS with the USB interface
// If set, also disable serial logging (DCORE_DEBUG_LEVEL=0 in platformio.ini)
//#define GPS_TRANSPARENT_UART

class DisplayDevice;

class Gps {
  public:
    enum class WaitFor {
        FIX_NO_WAIT = 0,
        FIX_TIME = -1,
        FIX_POS = -2,
    };

    /* init all gps stuff, incl port and config. */
    void begin();
    // Optional USB service during receiver detection and configuration waits.
    void setStartupPoll(void (*poll)()) { mStartupPoll = poll; }

    /* read and process data from serial, true if there was valid data. */
    bool handle();

    bool hasFix(DisplayDevice *display) const;

    /* Returns true if valid communication with the gps module was possible. */
    bool moduleIsAlive() const;

    bool isInsidePrivacyArea();

    uint8_t getValidSatellites() const;

    void showWaitStatus(const DisplayDevice *display) const;

    /* Returns current speed, negative value means unknown speed. */
    double getSpeed() const;

    String getHdopAsString() const;
    int getHdopHundredths() const { return mCurrentGpsRecord.getHdopHundredths(); }

    uint16_t getLastNoiseLevel() const;

    uint16_t getLastAntennaGain() const;

    uint8_t getLastJamInd() const;

    /* Collected informational messages as String. */
    String getMessages() const;

    String popMessage();

    /* Clears the collected informational messages. */
    void resetMessages();

    String getMessagesHtml() const;

    String getMessage(uint16_t idx) const;

    void setStatisticsIntervalInSeconds(uint16_t seconds);

    uint32_t getUptime() const;

    uint32_t getBaudRate();
    uint32_t configuredBaudRate() const { return mConfiguredBaudRate; }

    void pollStatistics();
    void superviseAcquisition();

    void handle(uint32_t milliSeconds);

    static PrivacyArea newPrivacyArea(double latitude, double longitude, int radius);

    void enableSbas();
    void disableSbas();

    GpsRecord getCurrentGpsRecord() const;
    GpsRecord getIncomingGpsRecord() const;
    bool currentTowEquals(uint32_t tow) const;
    bool hasTowTicks() const;
    int32_t getValidMessageCount() const;

    int32_t getMessagesWithFailedCrcCount() const;

    /* Number of times the UART receive buffer overflowed and data was lost. */
    uint32_t getRxOverflowCount() const;

    uint32_t getNumberOfAlpBytesSent() const;
    uint32_t getUnexpectedCharReceivedCount() const;

    bool softResetGps();
    bool coldStartGps();
    String receiverModel() const { return moduleIdentified() ? hw() : String("—"); }
    String receiverVersion() const { return mSwVersionShort; }
    uint32_t firstFixMs = 0;

    bool factoryReset();

    bool is_neo6() const;
    String getStartupBackupSummary() const;
    bool is_neo8() const;
    bool is_neo10() const;
    bool moduleIdentified() const { return hwString[0] != 0; }

  private:
    void (*mStartupPoll)() = nullptr;
    /* How the module has to be configured: legacy UBX-CFG-* messages
     * (u-blox 6 to 8) or UBX-CFG-VALSET configuration keys (u-blox 9 and newer,
     * protocol version 27+). */
    enum class CfgMode {
      LEGACY,
      VALSET,
    };
    /* Used if the module could not be identified via MON-VER. */
    CfgMode mCfgMode = CfgMode::LEGACY;
    /* Set when a MON-VER response was received. */
    bool mMonVerReceived = false;
    /* PROTVER from MON-VER times 100 (e.g. 4000 for 40.00), 0 if not reported. */
    uint16_t mProtocolVersion = 0;
    /* GLONASS listed in the supported GNSS of MON-VER (or unknown). */
    bool mSupportsGlonass = true;

    bool usesValset() const { return mCfgMode == CfgMode::VALSET; }
    /* Staged no-fix recovery: identified legacy modules (u-blox 5/6, M7, M8). */
    bool usesRecoveryLadder() const { return moduleIdentified() && !usesValset(); }

    /* ALP msgs up to 0x16A seen might be more? */
    static const int MAX_MESSAGE_LENGTH = 128 * 3;
    GpsUart mSerial;
    uint16_t mGpsBufferBytePos = 0;
    enum GpsReceiverState {
      GPS_NULL,
      NMEA_START,
      NMEA_DATA,
      NMEA_CHECKSUM1,
      NMEA_CHECKSUM2,
      NMEA_CR,
      NMEA_LF,

      UBX_SYNC,  // 0xB5
      UBX_SYNC1, // 0x62
      UBX_PAYLOAD,
      UBX_CHECKSUM,
      UBX_CHECKSUM1
    };
    enum class UBX_MSG {
        // NAV 0x01
        NAV_POSLLH = 0x0201,
        NAV_STATUS = 0x0301,
        NAV_DOP = 0x0401,
        NAV_SOL = 0x0601,  // Up to M8, removed in M9 and newer (use NAV-PVT)
        NAV_PVT = 0x0701,  // M7 and newer
        NAV_VELNED = 0x1201,
        NAV_TIMEGPS = 0x2001,
        NAV_TIMEUTC = 0x2101,
        NAV_SVINFO = 0x3001,
        NAV_SBAS = 0x3201,
        NAV_AOPSTATUS = 0x6001,

        // RXM 0x02

        // INF 0x04
        INF_ERROR = 0x0004,
        INF_WARNING = 0x0104,
        INF_NOTICE = 0x0204,
        INF_TEST = 0x0304,
        INF_DEBUG = 0x0404,

        // ACK 0x05
        ACK_ACK = 0x0105,
        ACK_NAK = 0x0005,

        // CFG 0x06
        CFG_PRT = 0x0006,  // Up to M8, replaced with CFG-UART1-* in M9 and newer
        CFG_MSG = 0x0106,  // Up to M8, replaced with CFG-MSGOUT-* in M9 and newer
        CFG_INF = 0x0206,  // Up to M8, replaced with CFG-INFMSG-* in M9 and newer
        CFG_RXM = 0x1106,
        CFG_VALSET = 0x8a06,  // M9 and newer
        CFG_VALGET = 0x8b06,  // M9 and newer
        CFG_RST = 0x0406,
        CFG_TP = 0x0706,
        CFG_TP5 = 0x3106,

        CFG_CFG = 0x0906,
        CFG_GNSS = 0x3e06,
        CFG_SBAS = 0x1606,
        CFG_NAVX5 = 0x2306,
        CFG_NAV5 = 0x2406,
        CFG_RINV = 0x3406,

        // MON 0x0A
        MON_VER = 0x040a,
        MON_HW = 0x090a,

        // AID 0x0B
        AID_INI = 0x010B,  // Only available in M6
        AID_HUI = 0x020B,  // Only available in M6
        AID_ALM = 0x300B,  // Only available in M6
        AID_EPH = 0x310B,  // Only available in M6
        AID_ALPSRV = 0x320B,  // Only available in M6
        AID_ALP = 0x500B,  // Only available in M6

        // TIM 0x0D
        // ESF 0x10

        // NMEA, special 0xF0
        NMEA_GGA = 0x00F0,
        NMEA_GLL = 0x01F0,
        NMEA_GSA = 0x02F0,
        NMEA_GSV = 0x03F0,
        NMEA_RMC = 0x04F0,
        NMEA_VTG = 0x05F0,
        NMEA_TXT = 0x41F0,

        // UBX, special 0xf1
    };
    // Key-ID pairs are used for the configuration of modules with protocol version 27+ (M9 and newer)
    enum class UBX_CFG_KEY_ID {
      CFG_UART1_BAUDRATE = 0x40520001,  // Type: U4
      CFG_UART1OUTPROT_NMEA = 0x10740002, // Type: L
      CFG_MSGOUT_UBX_MON_HW_UART1 = 0x209101b5,  // Type: U1, Output rate of the UBX-MON-HW message on port UART1
      CFG_MSGOUT_UBX_NAV_STATUS_UART1 = 0x2091001b, // Type: U1, Output rate of the UBX-NAV-STATUS message on port UART1
      CFG_MSGOUT_UBX_NAV_TIMEGPS_UART1 = 0x20910048,  // Type: U1, Output rate of the UBX-NAV-TIMEGPS message on port UART1
      CFG_MSGOUT_UBX_NAV_SBAS_UART1 = 0x2091006b,  // Type: U1, Output rate of the UBX-NAV-SBAS message on port UART1
      CFG_MSGOUT_UBX_NAV_POSLLH_UART1 = 0x2091002a,  // Type: U1, Output rate of the UBX-NAV-POSLLH message on port UART1
      CFG_MSGOUT_UBX_NAV_DOP_UART1 = 0x20910039,  // Type: U1, Output rate of the UBX-NAV-DOP message on port UART1
      CFG_MSGOUT_UBX_NAV_VELNED_UART1 = 0x20910043,  // Type: U1, Output rate of the UBX-NAV-VELNED message on port UART1
      CFG_MSGOUT_UBX_NAV_PVT_UART1 = 0x20910007,  // Type: U1, Output rate of the UBX-NAV-PVT message on port UART1
      CFG_SIGNAL_GLO_ENA = 0x10310025,  // Type: L, GLONASS enable
      CFG_NAVSPG_DYNMODEL = 0x20110021,  // Type: E1, Dynamic platform model, 0=portable, 2=stationary, 3=pedestrian, 4=automotive, 5=sea, 6..8=airborne, ...
      CFG_RINV_DUMP = 0x10c70001,  // Type: L, Dump data at startup
      CFG_RINV_BINARY = 0x10c70002,  // Type: L, Data is binary
      CFG_RINV_DATA_SIZE = 0x20c70003,  // Type: U1, Size of data (max 30)
      CFG_RINV_CHUNK0 = 0x50c70004,  // Type: X8, Data bytes 0-7, CHUNK1..3 follow with consecutive key IDs
    };
    // Layers bit field of CFG-VALSET (M9 and newer), selects where to store a configuration.
    // CFG-VALGET uses a different encoding for its single layer: 0 = RAM, 1 = BBR, 2 = Flash, 7 = Default.
    enum UBX_CFG_LAYER : uint8_t {
      RAM = 1,
      BBR = 2,
      FLASH = 4
    } aStatus;
    union GpsBuffer {
      uint8_t u1Data[MAX_MESSAGE_LENGTH];
      char charData[MAX_MESSAGE_LENGTH];
      struct __attribute__((__packed__)) UBX_HEADER {
        uint8_t syncChar1;
        uint8_t syncChar2;
        uint16_t ubxMsgId;
        uint16_t length;
      } ubxHeader;
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        uint16_t ubxMsgId;
      } ack;
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        uint8_t portId;
        uint8_t reserved0;
        uint16_t txReady;
        uint32_t mode;
        uint32_t baudRate;
        uint16_t inProtoMask;
        uint16_t outProtoMask;
        uint16_t reserved4;
        uint16_t reserved5;
      } cfgPrt;
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        uint16_t version;
        uint16_t mask1;
        uint32_t reserved0;
        uint8_t reserved1;
        uint8_t reserved2;
        uint8_t minSvs;
        uint8_t maxSvs;
        uint8_t minCno;
        uint8_t reserved5;
        uint8_t iniFix3d;
        uint8_t reserved6;
        uint8_t reserved7;
        uint8_t reserved8;
        uint16_t wknRollover;
        uint32_t reserved9;
        uint8_t reserved10;
        uint8_t reserved11;
        uint8_t usePpp;
        uint8_t useAop;
        uint8_t reserved12;
        uint8_t reserved13;
        uint16_t aopOrbMaxErr;
        uint32_t reserved3;
        uint32_t reserved4;
      } cfgNavx5;
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        uint8_t flags;
        char data[30];
      } cfgRinv;
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        uint8_t reserved;
        uint8_t lpMode;
      } cfgRxm;
      struct __attribute__((__packed__)) NavSvInfoChannel {
        uint8_t channel;
        uint8_t svId;
        uint8_t flags;
        uint8_t quality;
        uint8_t cno;
        int8_t elevation;
        int16_t azimuth;
        int32_t pseudorangeResidual;
      };
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        uint32_t iTow;
        uint8_t numCh;
        uint8_t globalFlags;
        uint16_t reserved;
        std::array<NavSvInfoChannel, 30> channels;
      } navSvInfo;
      static_assert(sizeof(NavSvInfoChannel) == 12
                    && offsetof(decltype(navSvInfo), channels) == sizeof(UBX_HEADER) + 8
                    && sizeof(navSvInfo) == sizeof(UBX_HEADER) + 8 + 30 * 12,
                    "Unexpected UBX NAV-SVINFO layout");
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        char swVersion[30];
        char hwVersion[10];
        // u-blox 6: romVersion followed by extensions, newer modules:
        // extensions only (FWVER=, PROTVER=, MOD=, supported GNSS, ...)
        char extension[10][30];
      } monVer;
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        uint32_t pinSel;
        uint32_t pinBank;
        uint32_t pinDir;
        uint32_t pinVal;
        uint16_t noisePerMs;
        uint16_t agcCnt; // AGC (Automatic Gain Control) Monitor, as percentage of maximum gain,range 0 to 8191 (100%)
        enum ANT_STATUS : uint8_t {
          INIT = 0,
          DONTKNOW = 1,
          OK = 2,
          SHORT = 3,
          OPEN = 4,
        } aStatus;
        enum ANT_POWER : uint8_t {
          OFF = 0,
          ON = 1,
          POWER_DONTKNOW = 2,
        } aPower;
        uint8_t flags;
        uint8_t reserved1;
        uint32_t usedMask;
        uint8_t vp[17]; //M6 25bytes, M8 only 17bytes?
        uint8_t jamInd; //cwSuppression / CW interference suppression level, scaled (0 = no CW jamming, 255 = strong CW jamming)
        uint16_t reserved3;
        uint32_t pinIrq;
        uint32_t pullH;
        uint32_t pullL;
      } monHwNew;
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        uint32_t pinSel;
        uint32_t pinBank;
        uint32_t pinDir;
        uint32_t pinVal;
        uint16_t noisePerMs;
        uint16_t agcCnt; // AGC (Automatic Gain Control) Monitor, as percentage of maximum gain,range 0 to 8191 (100%)
        enum ANT_STATUS : uint8_t {
          INIT = 0,
          DONTKNOW = 1,
          OK = 2,
          SHORT = 3,
          OPEN = 4,
        } aStatus;
        enum ANT_POWER : uint8_t {
          OFF = 0,
          ON = 1,
          POWER_DONTKNOW = 2,
        } aPower;
        uint8_t flags;
        uint8_t reserved1;
        uint32_t usedMask;
        uint8_t vp[25];
        uint8_t jamInd;
        uint16_t reserved3;
        uint32_t pinIrq;
        uint32_t pullH;
        uint32_t pullL;
      } monHw;
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        uint32_t iTow;
        int32_t lon;
        int32_t lat;
        int32_t height;
        int32_t hMsl;
        uint32_t hAcc;
        uint32_t vAcc;
      } navPosllh;
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        uint32_t iTow;
        GpsRecord::GPS_FIX gpsFix;
        uint8_t flags;
        uint8_t fixStat;
        uint8_t flags2;
        uint32_t ttff; // Time to first fix (millisecond time tag)
        uint32_t msss; // Milliseconds since Startup / Reset
      } navStatus;
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        uint32_t iTow;
        uint16_t gDop;
        uint16_t pDop;
        uint16_t tDop;
        uint16_t vDop;
        uint16_t hDop;
        uint16_t nDop;
        uint16_t eDop;
      } navDop;
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        uint32_t iTow;
        int32_t fTow;
        int16_t week;
        GpsRecord::GPS_FIX gpsFix;
        uint8_t flags;
        int32_t ecefX;
        int32_t ecefY;
        int32_t ecefZ;
        uint32_t pAcc;
        int32_t ecefVx;
        int32_t ecefVy;
        int32_t ecefVz;
        uint32_t sAcc;
        uint16_t pDop;
        uint8_t reserved1;
        uint8_t numSv;
        uint32_t reserved2;
      } navSol;
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        uint32_t iTow;
        uint16_t year;
        uint8_t month;
        uint8_t day;
        uint8_t hour;
        uint8_t min;
        uint8_t sec;
        uint8_t valid;  // bit0: validDate, bit1: validTime, bit2: fullResolved, bit3: validMag
        uint32_t tAcc;
        int32_t nano;
        GpsRecord::GPS_FIX fixType;
        uint8_t flags;
        uint8_t flags2;
        uint8_t numSV;
        int32_t lon;
        int32_t lat;
        int32_t height;
        int32_t hMSL;
        uint32_t hAcc;
        uint32_t vAcc;
        int32_t velN;
        int32_t velE;
        int32_t velD;
        int32_t gSpeed;
        int32_t headMot;
        uint32_t sAcc;
        uint32_t headAcc;
        uint16_t pDOP;
        uint16_t flags3;
        uint8_t reserved0[4];
        int32_t headVeh;
        int16_t magDec;
        uint16_t magAcc;
      } navPvt;
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        uint32_t iTow;
        int32_t velN;
        int32_t velE;
        int32_t velD;
        uint32_t speed;
        uint32_t gSpeed;
        int32_t  heading;
        uint32_t sAcc;
        uint32_t cAcc;
      } navVelned;
      struct __attribute__((__packed__)) UbxNavTimeGps {
        UBX_HEADER ubxHeader;
        uint32_t iTow;
        int32_t fTow;
        int16_t week;
        int8_t leapS;
        uint8_t valid; // 1 = TOW; 2 = week; 4 = leap seconds
        uint32_t tAcc;
      } navTimeGps;
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        uint32_t iTow;
        uint32_t tAcc;
        int32_t nano;
        uint16_t year;
        uint8_t month;
        uint8_t day;
        uint8_t hour;
        uint8_t minute;
        uint8_t sec;
        uint8_t valid; // 1 == validTOW // 2 == validWKN // 4 == validUTC
      } navTimeUtc;
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        uint32_t iTow;
        uint8_t geo;
        uint8_t mode;
        int8_t sys;
        uint8_t service;
        uint8_t cnt;
        uint8_t reserved0[3];
        // ignore further data
      } navSbas;
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        uint32_t iTow;
        uint8_t config;
        uint8_t status;
        uint8_t reserved0;
        uint8_t reserved1;
        uint32_t avail;
        uint32_t reserved2;
        uint32_t reserved3;
      } navAopStatus;
      struct __attribute__((__packed__)) AidIni {
        UBX_HEADER ubxHeader;
        int32_t ecefXorLat;
        int32_t ecefYorLon;
        int32_t ecefZorAlt;
        uint32_t posAcc;
        uint16_t tmCfg;
        uint16_t wn;
        uint32_t tow;
        int32_t towNs;
        uint32_t tAccMs;
        uint32_t tAccNs;
        int32_t clkDorFreq;
        uint32_t clkDaccOrFreqAcc;
        enum FLAGS : uint32_t {
          POS = 1,
          TIME = 1 << 1,
          CLOCK_D = 1 << 2,
          TP = 1 << 3,
          CLOCK_F = 1 << 4,
          LLA = 1 << 5,
          ALT_INV = 1 << 6,
          PREV_TM = 1 << 7,
        } flags;
      } aidIni;
      struct __attribute__((__packed__)) AidHui {
        UBX_HEADER ubxHeader;
        uint32_t health;
        double utcA0;
        double utcA1;
        int32_t utcTOW;
        int16_t utcWNT;
        int16_t utcLS;
        int16_t utcWNF;
        int16_t utcDN;
        int16_t utcLSF;
        int16_t utcSpare;
        float klobA0;
        float klobA1;
        float klobA2;
        float klobA3;
        float klobB0;
        float klobB1;
        float klobB2;
        float klobB3;
        enum class Flags : uint32_t {
          health = 1,
          utc = 1 << 1,
          klob = 1 << 2,
        } flags;
      } aidHui;
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        uint8_t idSize;
        uint8_t type;
        uint16_t ofs;
        uint16_t size;
        uint16_t fileId;
        uint16_t dataSize;
        uint8_t id1;
        uint8_t id2;
        uint32_t id3;
      } aidAlpsrvClientReq;
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        uint32_t predTow;
        uint32_t predDur;
        int32_t age;
        uint16_t predWno;
        uint16_t almWno;
        uint32_t reserved1;
        uint8_t svs;
        uint8_t reserved2;
        uint16_t reserved3;
      } aidAlpStatus;
      struct __attribute__((__packed__)) {
        UBX_HEADER ubxHeader;
        char message[MAX_MESSAGE_LENGTH - 6];
      } inf;
    };
    GpsBuffer mGpsBuffer;
    GpsReceiverState mReceiverState = GPS_NULL;
    uint32_t mMessageStarted = 0;
    uint32_t mGpsUptime = 0;
    uint32_t mFoundBaudRate = 0;
    uint32_t mConfiguredBaudRate = 0;
    void setSerialBaud(uint32_t baud) {
      if (mSerial.setBaudRate(baud)) mConfiguredBaudRate = baud;
      else log_e("Failed to set GPS baud rate to %u", unsigned(baud));
    }
    uint8_t mUbxChA = 0;
    uint8_t mUbxChB = 0;
    std::vector<String> mMessages;
    bool mAckReceived = false;
    bool mNakReceived = false;
    /* MsgId of the last received ack or nak message. */
    uint16_t mLastAckMsgId;
    uint32_t mGpsPayloadLength;
    uint16_t mValidMessagesReceived = 0;
    uint16_t mMessagesWithFailedCrcReceived = 0;
    uint32_t mUnexpectedCharReceivedCount = 0;
    uint8_t mNmeaChk;
    uint16_t mLastNoiseLevel;
    uint16_t mLastGain;
    uint8_t mLastJamInd;
    AlpData mAlpData;
    bool mAidIniSent = false;
    /* record that was last received */
    GpsRecord mCurrentGpsRecord;
    /* record that is currently filled with data. */
    GpsRecord mIncomingGpsRecord;
    uint8_t mLastFixBits = 0xff; // report the first solution, including no fix
    void logFixFlags(const char *source, uint8_t flags);
    /* last time, when the ESP clock was adjusted to the GPR UTC time,
     * in millis ticker. */
    uint32_t mLastTimeTimeSet = 0;
    /* Last NAV-TIMEGPS message or fallback poll, in millis ticker. */
    uint32_t mLastTimeGpsActivityMs = 0;
    /* NAV-TIMEGPS interval last requested from the module, in seconds. */
    uint8_t mTimeGpsInterval = 0;
    /* GPS week as received with time. */
    uint32_t mLastGpsWeek = 0;
    /* Number of bytes sent for alp request. */
    uint32_t mAlpBytesSent = 0;
    uint32_t mLastAidIniSaveMs = 0;
    uint32_t mRecoveryStartMs = 0;
    uint32_t mNoFixBaseS = 0;
    uint32_t mRecoveryLastColdS = 0;
    uint32_t mRecoveryLastPersistS = 0;
    uint8_t mRecoveryStage = 0;
    uint16_t mBbrAlmCount = 0;
    uint16_t mBbrEphCount = 0;
    uint8_t mSvSeen = 0;
    uint8_t mSvStrong = 0;
    uint8_t mSvUsed = 0;
    uint8_t mSvBestCno = 0;
    uint8_t mBbrAlmReplies = 0;
    uint8_t mBbrEphReplies = 0;
    bool mBbrTimeReplied = false;
    bool mBbrRtcValid = false;
    bool mCheckingBackupData = false;
    bool mConfigWasResent = false;
    String mSwVersionShort;
    /* If true a outdated gps cfg was detected. */
    bool mGpsNeedsConfigUpdate = false;
    bool mCfgRxmPollSent = false;
    bool mCfgRxmPollReceived = false;
    uint8_t mCfgRxmLpMode = 0;
    static const String INF_SEVERITY_STRING[];

    std::array<char, 10> hwString = {};

    static const unsigned int RINV_MAX_DATA_LENGTH = 30;
    static String configMarker();
    void checkConfigMarker(const String &marker);
    void writeConfigMarkerValset();
    void pollConfigMarkerValset();
    void configureGpsModule();
    void configureLegacyNavigation();
    void showNeo6WaitStatus() const;

    void checkBackupData();

    void loadRecoveryState();
    void persistRecoveryState(uint32_t accumulatedS);
    void resetNavData();
    void clearRecoveryStateIfFixed();

    bool encode(uint8_t data);

    bool setBaud();

    void identifyModule();

    String hw() const;

    bool checkCommunication();

    bool waitForRestart(const uint16_t timeoutMs);

    void addStatisticsMessage(String message);

    void sendUbx(uint16_t ubxMsgId, const uint8_t *payload = {}, uint16_t length = 0);

    void sendUbx(UBX_MSG ubxMsgId, const uint8_t *payload = {}, uint16_t length = 0);
    void sendUbxCfg(enum UBX_CFG_LAYER layer, UBX_CFG_KEY_ID keyId, uint32_t value);  // Only for VALSET capable modules (M9 and newer)

    bool sendAndWaitForAck(UBX_MSG ubxMsgId, const uint8_t *buffer = {}, size_t size = 0, const uint16_t timeoutMs = 200);
    bool sendCfgAndWaitForAck(enum UBX_CFG_LAYER layer, UBX_CFG_KEY_ID keyId, uint32_t value, const uint16_t timeoutMs = 200);  // Only for VALSET capable modules (M9 and newer)
    bool waitForData(const uint16_t timeoutMs);

    void parseUbxMessage();

    void parseNmeaMessage() const;

    void sendUbxDirect();

    void aidIni();

    void enableAlpIfDataIsAvailable();

    void checkForCharThatCausesMessageReset(uint8_t data);

    static uint8_t hexCharToInt(uint8_t data);

    static double haversine(double lat1, double lon1, double lat2, double lon2);

    static void randomOffset(PrivacyArea &p);

    static bool validNmeaMessageChar(uint8_t chr);

    bool setMessageInterval(UBX_MSG msgId, uint8_t seconds, bool waitForAck = true);
    bool setMessageInterval(UBX_CFG_KEY_ID msgId, uint8_t seconds, bool waitForAck = true);

    /* Make sure fresh GPS data can be added to the current internal record.
     * Add TOW and millis ticks to the record if not already set,
     * force record switch and creation of a new record if tow existed
     * but changed.
     */
    void prepareGpsData(uint32_t tow, uint32_t messageStartedMillisTicks);



    void handleUbxNavSvInfo();
    void handleUbxCfgValget();
    void handleUbxNavTimeGps(const GpsBuffer::UbxNavTimeGps & message, const uint32_t receivedMs, const uint32_t delayMs);
    void handleUbxAidIni(const GpsBuffer::AidIni &message);
    void handleUbxAidHui(const GpsBuffer::AidHui &massage) const;
};

#endif
