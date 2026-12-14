#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  config.h — project-wide settings
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  Blog : https://blog.naver.com/ozsys/223024987084
 *  License: CC BY-NC 4.0 (see Appendix G)
 * ════════════════════════════════════════════════════════════════
 *
 *  [Role of this file]
 *    Gathers in one place "every value that might change" in this project:
 *    board type, pin numbers, timing, thresholds, NVS keys, debug options
 *    and so on. Magic numbers scattered across the source make maintenance
 *    harder, so skimming config.h alone shows "everything tunable" in the
 *    project.
 *
 *  [Design principles]
 *    1. Values fixed at compile time are constants via #define
 *    2. Values that change at run time (log level, door re-trigger timeout
 *       etc.) are declared extern + stored in NVS
 *    3. Board differences are branched at compile time with #if defined()
 *    4. Comments explain "why this value", not "the value"
 *
 *  [Cautions when editing]
 *    - Editing this file recompiles almost every .cpp
 *    - When changing a GPIO pin, check the actual hardware wiring too
 *    - Never rename an NVS key once it has been deployed
 *      (existing users' registrations would vanish)
 *
 *  [Phase 1 vs Phase 2]
 *    This file holds only the constants of Phase 1 (the BLE core).
 *    Constants for the Wi-Fi captive portal (Phase 2) are kept separately in
 *    wifi_config.h to keep the module boundary clear.
 * ════════════════════════════════════════════════════════════════
 */


// ═══════════════════════════════════════════════════════════
//  Firmware identification
// ═══════════════════════════════════════════════════════════
// Referenced everywhere: boot banner, CLI `ver` command, web UI footer etc.
// When bumping the version in your own derived project, edit only these two lines.
#define FW_VERSION          "1.0.0"
#define FW_DATE             __DATE__    // date at compile time (automatic)

// [BLE device name rules]
//   Final form: "FABLE-XXXXXXXX-KEY"  (e.g. "FABLE-4189E2E0-KEY")
//     - "FABLE-"   : project prefix
//     - "XXXXXXXX" : CRC32 of the BT MAC address (8 hex digits, unique per device)
//     - "-KEY"     : marks the HID keyboard service (shown with a keyboard
//                    icon in the iPhone BT menu, so the user grasps its meaning)
//
//   The Wi-Fi SSID uses this name with only "-KEY" removed: "FABLE-XXXXXXXX".
//   So the BLE name and the Wi-Fi SSID share the 8-digit identifier → the same device at a glance.
#define DEVICE_NAME_PREFIX  "FABLE"


// ═══════════════════════════════════════════════════════════
//  Board selection (enable exactly one)
// ═══════════════════════════════════════════════════════════
// Each board has its built-in RGB LED on a different GPIO, so we branch.
// For a new board, enable BOARD_ESP32_S3_CUSTOM and set RGB_LED_PIN below
// to the actual pin number.
#define BOARD_ESP32_S3_DEVKITC      // ESP32-S3 DevKitC-1  (built-in RGB: GPIO 48)
//#define BOARD_ESP32_S3_AITHINKER  // AI-Thinker ESP32-S3 (built-in RGB: GPIO 38)
//#define BOARD_ESP32_S3_CUSTOM     // custom board (set the GPIO below)


// ═══════════════════════════════════════════════════════════
//  GPIO pin assignment
// ═══════════════════════════════════════════════════════════
// [Built-in RGB LED pin chosen per board]
#if defined(BOARD_ESP32_S3_DEVKITC)
  #define RGB_LED_PIN       48      // DevKitC-1's built-in WS2812
#elif defined(BOARD_ESP32_S3_AITHINKER)
  #define RGB_LED_PIN       38      // AI-Thinker's built-in RGB
#elif defined(BOARD_ESP32_S3_CUSTOM)
  #define RGB_LED_PIN       48      // ← edit to match your board
#endif

// [Common GPIOs that need external wiring]
//
// Learn-key input. Configured as INPUT_PULLUP, active LOW.
//   short press (< 2 s)  : enter pairing mode
//   long press (≥ 10 s)  : factory reset (BLE + Wi-Fi both reset)
//   Designed to reuse the ESP32-S3's BOOT button (GPIO0) as is.
#define PAIRING_PIN         11//0

// Door-lock control output.
//   Connects to the anode side of the AQY212EH solid-state relay.
//   A HIGH output → LED → phototransistor → relay ON.
//   A 150 Ω resistor between the anode and the GPIO is required to limit
//   the LED drive current. (Operates at VF=1.25V, IF=13.7mA)
#define DOOR_SW_PIN         8//42

// Proximity status output (option for an external indicator).
//   HIGH while a registered iPhone is judged Near.
//   For wiring an LED or buzzer directly to announce "someone has arrived".
//   If unused, it need not be wired (it only uses up a pin).
#define PRESENCE_DET_PIN    12//41


// ═══════════════════════════════════════════════════════════
//  WS2812B RGB LED settings
// ═══════════════════════════════════════════════════════════
// [Mind the brightness]
//   Even a single WS2812B is very bright. Built into a case, the reflected
//   light can be unpleasant, so 10-30 is recommended in practice. 255 is
//   for checking that it lights at all.
#define RGB_BRIGHTNESS      15      // 0-255, default 15 (= about 6%)

// [Per-state colour macros]
//   R, G, B 3-tuples, expanded straight into led_ctrl::led_set().
//   e.g. led_set(COLOR_GREEN) → led_set(0, RGB_BRIGHTNESS, 0)
#define COLOR_OFF           0,              0,              0
#define COLOR_GREEN         0,              RGB_BRIGHTNESS, 0
#define COLOR_BLUE          0,              0,              RGB_BRIGHTNESS
#define COLOR_RED           RGB_BRIGHTNESS, 0,              0
#define COLOR_WHITE         RGB_BRIGHTNESS, RGB_BRIGHTNESS, RGB_BRIGHTNESS


// ═══════════════════════════════════════════════════════════
//  BLE settings
// ═══════════════════════════════════════════════════════════
// [Registered device limit]
//   About 80 bytes per NVS slot → 30 × 80 = 2.4 KB.
//   Realistic usage: 6 family members × 5 personal devices (iPhone, Watch,
//   iPad, MacBook, AirPods etc.) = about 30 is enough.
//   To go higher, test the NVS partition size (default 24 KB) and battery.
#define MAX_DEVICE_NUM      30

// [Maximum device label length]
//   The user-given name stored in NVS. Length in UTF-8 bytes.
//   One Hangul character = 3 bytes, so 32 bytes = about 10 Hangul characters, or a mix.
//   e.g. "Mom's iPhone" (12 bytes), "Aaron's Apple Watch" (19 bytes)
#define LABEL_MAX           32

// [Pairing mode timeout]
//   The time allowed from a short learn-key press until FABLE-... is
//   tapped in the iPhone's BT menu.
//   Too short is stressful to operate; too long exposes the device to
//   accidental pairing. 60 s is a practical balance of UX and security.
#define PAIRING_TIMEOUT_SEC 60

// [Bonding PIN]
//   This project uses Just Works pairing, so no PIN is ever shown to the
//   user. This number is a nominal fixed value NimBLE requires internally.
#define BLE_PASSKEY         123456

// [BLE scan timing]
//   SCAN_INTERVAL : scan period (ms)
//   SCAN_WINDOW   : time actually receiving within each period (ms, ≤ INTERVAL)
//   duty cycle    : WINDOW / INTERVAL
//
// [Why a 30% duty — yielding to Wi-Fi coex]
//   This project keeps a Wi-Fi AP running at all times. If BLE occupies
//   nearly 100% of 2.4 GHz (e.g. WINDOW=99 ms / INTERVAL=100 ms), the
//   iPhone's WPA2 4-way handshake (tens to hundreds of ms) times out and
//   ends in "unable to join". The captive portal cannot appear either.
//
//   Fix   : lower the duty to 30% and give Wi-Fi 70% of the airtime.
//   Effect: iPhone BLE adverts come every 20-1285 ms, so even at 30% duty
//           there is practically no detection delay (at least one in every
//           3-4 adverts is caught).
#define SCAN_TIME_SEC       1       // how often scan results are cleaned up (s)
#define SCAN_INTERVAL       100     // scan interval (ms)
#define SCAN_WINDOW         30      // scan window (ms) — 30% duty

// [Wait after disconnecting]
//   Time for NimBLE to send the disconnect packet and tidy up its state.
//   Too short and the iPhone may be left with a "disconnected" error notice.
#define DISCONNECT_DELAY_MS 1000


// ═══════════════════════════════════════════════════════════
//  Door control
// ═══════════════════════════════════════════════════════════
// [Relay ON duration]
//   Most ordinary digital door locks need at least 0.5-1 s to recognise an
//   "open signal". Too short and they do not react; too long wastes relay
//   life and power. 1000 ms is the safe value by measurement.
#define DOOR_PULSE_MS       1000

// [Re-trigger suppression time (cooldown)]
//   Minimum interval (s) after the door has opened before it opens again.
//   Stops the door opening repeatedly while an iPhone stays nearby.
//   5 s ≈ a realistic lower bound for "open the door, go in and close it".
//   ※ Stored in NVS; changeable to 1-60 s with CLI `timeout <sec>` or the web UI.
#define DOOR_RETRY_TIMEOUT  5


// ═══════════════════════════════════════════════════════════
//  RSSI proximity decision
// ═══════════════════════════════════════════════════════════
// [Near / Far hysteresis]
//   With a single threshold, small RSSI fluctuations make the state chatter.
//   A 10 dB gap between entering and leaving stabilises it:
//     Near entry : RSSI ≥ threshold
//     Far switch : RSSI ≤ threshold - HYSTERESIS_DB
//   A larger value is more stable but less responsive. 10 dB is a practical balance.
#define HYSTERESIS_DB       10

// [Weak-signal count limit]
//   A single packet may be weak momentarily, so Far is only decided after
//   N or more consecutive weak signals. So as not to be fooled by "one blip of noise".
#define WEAK_SIGNAL_CNT_MAX 5

// [Scan not-seen timeout]
//   If no advert at all arrives for N seconds in the Near state, force Far.
//   A safety net that at once catches the iPhone's BT being off, a flat
//   battery or a sudden departure.
//   2 s = twice the upper bound of the iPhone advert period (about 1 s) → one miss is tolerated.
#define MISS_TIMEOUT_SEC    5

// [Long-stay reopen period]
//   Even if an iPhone stays nearby for a long time, every 30 s it is treated
//   as "newly arrived" and the door reopens. For deliveries and visitors.
//   In other words, if the same person stands in front for 30 s or more, the door opens again.
#define LOSS_TIMEOUT_SEC    30

// ── Automatic RSSI learning (average based on the passive scan) ───────
// [Why automatic learning]
//   Each installation differs (thickness, material, mounting height), so the
//   absolute RSSI can differ by tens of dB. No single fixed threshold suits everyone.
//   So the "advert RSSI at first registration" is measured automatically and
//   used as a personal threshold.
//
// [Flow]
//   1. At pairing/re-learning the threshold is only marked 0
//      (the actual measurement happens after the next reboot).
//   2. After the reboot, collect that slot's RSSI RSSI_LEARN_COUNT times.
//   3. Drop one maximum and one minimum and store the average of the remaining 3 as the threshold.
// [Why after a reboot]
//   RSSI just before/after pairing fluctuates widely with handshake RF activity.
//   Ordinary advert RSSI reflects the signal strength at the real usage distance accurately.
// [Why drop the maximum/minimum]
//   Removes momentary multipath reflections or interference peaks as outliers.
//   Dropping one extreme each from 5 samples gives a stable "average of the core 3".
#define RSSI_LEARN_COUNT    5

// [Valid RSSI range]
//   Values outside this range are not added to the learning buffer (noise filter).
//     RSSI_MAX_VALID = -20 : -20 dBm or more is unrealistic for a door installation (too close)
//     RSSI_MIN_VALID = -98 : -98 dBm or less is at the receiver's noise floor
#define RSSI_MAX_VALID      (-20)
#define RSSI_MIN_VALID      (-98)
 

// ═══════════════════════════════════════════════════════════
//  System reliability
// ═══════════════════════════════════════════════════════════
// [Watchdog Timer (WDT)]
//   Reboots automatically if the main loop does not feed it for 30 s.
//   Guards against: code hangs, deadlocks, interrupt storms, a hung BLE stack.
//   The last line of defence for embedded stability.
#define WDT_TIMEOUT_SEC     30

// [Periodic automatic reboot]
//   Reboots itself every 10 days (864000 s).
//   Why: periodically restore the small heap fragmentation and memory
//        fragmentation that build up over long runs to a "clean initial state".
//   An embedded-industry adage: "an occasional reboot is the surest stability guarantee".
//   The user hardly notices the reboot (about 3 s).
#define AUTO_REBOOT_SEC     864000

// [Factory reset hold time]
//   Holding the learn key for 10 s or more triggers a factory reset.
//   BLE device list + NimBLE bonds + Wi-Fi settings all back to factory state.
//   The "last way out" when every other means of recovery is lost.
#define LONGKEY_SEC         10

// [NVS validity magic number]
//   Identifies from the first NVS value "is this an area our project initialised".
//   0xFAB1E002 = an arbitrary mapping of "FABLE v2 data".
//   ※ Changing this value wipes every registration of existing users.
#define EEPROM_MAGIC        0xFAB1E002


// ═══════════════════════════════════════════════════════════
//  NVS (Non-Volatile Storage) key definitions — Phase 1 (BLE core)
// ═══════════════════════════════════════════════════════════
// The ESP32's flash-based key-value store. Data survives power loss.
//
// [Separate namespaces]
//   The keys in this file are stored in the "fable_dp" namespace (Phase 1
//   items such as BLE device registrations and door settings).
//   Wi-Fi AP settings live separately in the "fable_wifi" namespace (see wifi_config.h).
//   This split makes a two-level factory reset possible:
//     - BLE only reset : delete only fable_dp → Wi-Fi kept
//     - Full reset     : delete both fable_dp and fable_wifi
//
// [Key names never change]
//   Never rename a key once it has been deployed. Existing users'
//   registrations would become invisible (not lost — the new key simply
//   returns an empty value).
#define NVS_NAMESPACE       "fable_dp"       // BLE core namespace
#define NVS_KEY_MAGIC       "magic"          // validity magic (marks initialisation done)
#define NVS_KEY_RPOS        "rpos"           // next registration slot (ring buffer pointer)
#define NVS_KEY_DEV_PREFIX  "dev"            // device slot key prefix
                                             //   actual keys: dev00, dev01, ..., dev29
#define NVS_KEY_TIMEOUT     "door_tmout"     // re-trigger suppression time (changeable at run time)


// ═══════════════════════════════════════════════════════════
//  Debug / log settings
// ═══════════════════════════════════════════════════════════
#define DEBUG_SERIAL        Serial          // log output target (USB serial)
#define DEBUG_BAUD          115200          // baud rate (115200 is the industry standard)
#define ENABLE_DEBUG        1               // set to 0 and every DBG() macro becomes
                                            // an empty statement (for release builds)

// [Log level scheme]
//   Changeable at run time with CLI `loglevel N` (short `ll N`).
//   The larger the value, the more logs appear (cumulative).
//
//     LL=0 (NONE)    : no logs at all (extreme setting for field deployment)
//     LL=1 (ERROR)   : errors only (production, for tracing problems)
//     LL=2 (INFO)    : errors + major events (default, normal operation)
//     LL=3 (DEBUG)   : + debug messages (during development)
//     LL=4 (VERBOSE) : + detail (every scan result etc.)
//     LL=5 (ALL)     : + everything (even non-RPA devices)
#define LOG_LEVEL_NONE      0
#define LOG_LEVEL_ERROR     1
#define LOG_LEVEL_INFO      2
#define LOG_LEVEL_DEBUG     3
#define LOG_LEVEL_VERBOSE   4
#define LOG_LEVEL_ALL       5
#define LOG_LEVEL_DEFAULT   LOG_LEVEL_INFO   // default level at boot (ll=2)

// [Global log level variable]
//   Defined in serial_cli.cpp and changed by CLI commands.
//
//   ※ Why the "g_fable_" prefix:
//      The internal NVS library of Arduino-ESP32 Core 3.3.x (misc_nvs.o)
//      already defines a global called 'g_log_level', so declaring it simply
//      as 'g_log_level' causes a "multiple definition" linker error the moment
//      WiFi is included.
//      A prefix separates the name space and avoids the clash.
extern uint8_t g_fable_log_level;

// [Asynchronous log functions]
//   Queued on a FreeRTOS queue, so they are safe to call from anywhere,
//   BLE callbacks or ISRs. Calling Serial.print() directly would block the
//   BLE stack and miss scan packets.
//
//     fable_log     : ordinary context (loop, ordinary functions)
//     fable_log_isr : ISR context (IRAM_ATTR Ticker callbacks etc.)
//
//   ※ The "fable_" prefix: avoids a name clash with the ESP32 core's built-in log_printf().
extern void fable_log(const char* fmt, ...);
extern void fable_log_isr(const char* fmt, ...);

// [Debug macros]
//   The log-level check is built into the macro to keep call sites short.
//   Below the level the macro body never runs, so the performance cost is minimal.
//
//   Conventions:
//     DBG   : LOG_LEVEL_DEBUG   and above (debug messages)
//     DBGV  : LOG_LEVEL_VERBOSE and above (detail)
//     DBGI  : LOG_LEVEL_INFO    and above (major events)
//     DBGE  : LOG_LEVEL_ERROR   and above (errors)
//     DBGLN : DBG + automatic line break
//     DBGA  : LOG_LEVEL_ALL (everything, including non-RPA)
//     DBG_ISR / DBGE_ISR : for ISR context (short path placed in IRAM)
#if ENABLE_DEBUG
  // ordinary context
  #define DBG(...)      do { if(g_fable_log_level >= LOG_LEVEL_DEBUG)   fable_log(__VA_ARGS__); } while(0)
  #define DBGV(...)     do { if(g_fable_log_level >= LOG_LEVEL_VERBOSE) fable_log(__VA_ARGS__); } while(0)
  #define DBGI(...)     do { if(g_fable_log_level >= LOG_LEVEL_INFO)    fable_log(__VA_ARGS__); } while(0)
  #define DBGE(...)     do { if(g_fable_log_level >= LOG_LEVEL_ERROR)   fable_log(__VA_ARGS__); } while(0)
  #define DBGLN(s)      do { if(g_fable_log_level >= LOG_LEVEL_DEBUG)   fable_log("%s\n", (const char*)(s)); } while(0)
  #define DBGA(...)     do { if(g_fable_log_level >= LOG_LEVEL_ALL)     fable_log(__VA_ARGS__); } while(0)

  // ISR context only (placed in IRAM, short and fast)
  #define DBG_ISR(...)  do { if(g_fable_log_level >= LOG_LEVEL_DEBUG)   fable_log_isr(__VA_ARGS__); } while(0)
  #define DBGE_ISR(...) do { if(g_fable_log_level >= LOG_LEVEL_ERROR)   fable_log_isr(__VA_ARGS__); } while(0)
#else
  // with ENABLE_DEBUG=0 everything becomes an empty statement → removed entirely by the compiler (release optimisation)
  #define DBG(...)
  #define DBGV(...)
  #define DBGI(...)
  #define DBGE(...)
  #define DBGLN(s)
  #define DBGA(...)
  #define DBG_ISR(...)
  #define DBGE_ISR(...)
#endif
