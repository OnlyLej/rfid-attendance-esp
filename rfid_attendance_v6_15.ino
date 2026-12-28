/*
 * ============================================================
 * ESP32 RFID Attendance System - V6.15
 * ============================================================
 * Changes from V6.12:
 *   - Whitelist: downloads to SD first, then parses; a pending queue
 *     no longer cancels the fetch; incomplete lists are rejected.
 *   - Button: just count presses, any rhythm (sampled by a timer).
 *       1 status   2 pause/resume upload   3 refresh whitelist
 *       4 test mode   5 force upload   hold 3 s = setup
 *   - Status screen shows the last buzzer event.
 *   - Setup page can change API URL / key (blank = keep).
 *   - A 4xx upload error no longer deletes the queue.
 *
 * Changes from V6.11:
 *
 *  FIX #15 - Never record attendance with an untrusted clock
 *   - Removed restoring the DS3231 from /rtc.cfg (that is the last
 *     NTP sync, which can be months old).
 *   - DS3231 power loss (OSF) or a clock behind the last known good
 *     time blocks scans until NTP sync succeeds.
 *   - OSF is no longer cleared at boot; only a real sync clears it.
 *   - Oscillator forced on while on battery; NTP writes are verified.
 *   - DS3231 is resynced every 30 min while online.
 *
 * Changes from V6.10:
 *
 *  FEATURE — Test mode (quad-click to toggle)
 *   Four quick clicks (BTN_QUAD) toggles Test Mode on/off. While
 *   active, every card scan looks the student up and shows their
 *   name + section on the OLED/LCD (and over Serial) but never
 *   touches the queue or the whitelist status — no attendance is
 *   marked, no SD writes happen. The idle screen shows a
 *   "*** TEST MODE ***" banner so it can't be left on by mistake.
 *
 *  FEATURE — Serial scan timing log
 *   Every real (non-test) scan now prints a "Card detected" line
 *   the instant the UID is read, and an "Attendance marked" line
 *   with the elapsed ms right after the write completes — Serial
 *   only, no OLED/LCD change. Useful for measuring end-to-end
 *   scan latency.
 *
 * Changes from V6.7:
 *
 *  FIX #13 — Software clock fallback when no DS3231 is present
 *   Previously, if the DS3231 wasn't detected, rtcAvailable stayed
 *   false forever and every time-dependent function (timestamps,
 *   display, stale-queue purge, new-day detection) silently fell
 *   back to placeholders/zeros for the whole session — even once
 *   WiFi/NTP time was available. Now, with no DS3231: WiFi+internet
 *   is required to obtain time via NTP, after which the device
 *   tracks time itself (millis()-offset from the synced NTP epoch)
 *   and behaves as if it had a working RTC, including a periodic
 *   NTP resync to correct millis() drift. If there's no DS3231 AND
 *   no WiFi/internet available at boot, the device halts on a
 *   "Cannot Initiate" screen instead of running with a broken clock.
 *
 * Changes from V6.6:
 *
 *  FIX #10 — Upload no longer blocked by stale hasInternet flag
 *   uploadQueueToServer() used to hard-return false if the cached
 *   hasInternet flag was false, which could stay false for up to
 *   90s after boot (or indefinitely if the connectivity-check
 *   endpoint is filtered by the network but the real server isn't).
 *   It now just requires WiFi.status()==WL_CONNECTED and lets the
 *   actual HTTP POST result decide success/failure — the existing
 *   code<=0 path already preserves the queue on network failure,
 *   so there's no downside to just trying.
 *
 *  FIX #11 — Faster internet recheck while a queue is pending
 *   The periodic internet recheck ran every INTERNET_CHECK_MS
 *   (90s) unconditionally. Now it runs every
 *   INTERNET_CHECK_FAST_MS (5s) whenever queueCount>0, so a
 *   pending offline queue uploads within seconds of connectivity
 *   returning instead of waiting up to 90s.
 *
 *  FIX #12 — WiFi-lost detection debounced
 *   A single momentary WiFi.status() blip (weak signal, AP
 *   roaming, interference) used to immediately flip wasOffline
 *   to true, and the very next reconnect would fire a fresh
 *   internet check + NTP sync + queue upload/whitelist attempt.
 *   On flaky WiFi this caused frequent, seemingly random network
 *   activity. WiFi is now only declared "lost" after it has been
 *   down continuously for WIFI_OFFLINE_CONFIRM_MS (3s), filtering
 *   out short blips before they trigger any of that activity.
 *
 * ============================================================
 * Changes from V6.5:
 *
 *  FIX #1 — Chunked transfer-encoding parser replaced
 *   V6.5's state machine started in CS_SIZE, eating the first
 *   real data bytes as a size line.  Also confused chunk-trailing
 *   \r\n with chunk-leading size lines, dropping ~4 records per
 *   fetch.  New approach: let HTTPClient handle chunked decoding
 *   (it does so internally after redirect resolution); we read
 *   raw stream bytes directly with no chunk stripping at all.
 *   If the server actually sends raw chunked bytes (non-redirected
 *   path), a lightweight size-line skipper is applied only when
 *   a Transfer-Encoding: chunked header is confirmed.
 *
 *  FIX #2 — hasInternet tracked reliably; independent retry
 *   hasInternet was only set inside syncRTCFromNTP().  A transient
 *   failure locked it to false forever.  Now a dedicated
 *   checkAndSetInternet() runs every INTERNET_CHECK_MS (90 s)
 *   independently of NTP, and the result is always stored in
 *   hasInternet.  fetchWhitelistFromServer() calls it directly
 *   instead of relying on the cached flag when it matters.
 *
 *  FIX #3 — Double whitelist fetch on boot eliminated
 *   lastWhitelistRefresh was set to 0 when studentCount==0 after
 *   the boot fetch, causing loop() to trigger a second fetch on
 *   the very first iteration.  Now lastWhitelistRefresh is always
 *   set to millis() after the boot fetch regardless of result;
 *   the loop retry uses a shorter WHITELIST_RETRY_MS interval
 *   (15 min) so it still retries if the first fetch truly failed,
 *   but only after a real delay.
 *
 *  FIX #4 — studentCount correct on boot from cached SD data
 *   getWhitelistCount() is now called AFTER SD.begin() succeeds
 *   and initFS() runs.  Previously it was called immediately after
 *   initFS() but before the SD mount was confirmed stable, causing
 *   a spurious 0.  Also, a failed fetch no longer touches
 *   studentCount — it keeps whatever the SD already had.
 *
 *  FIX #5 — fetchWhitelistFromServer() verifies internet live
 *   Instead of trusting the cached hasInternet flag (which may be
 *   stale), the function calls checkInternet() directly and bails
 *   within ~8 s if offline, avoiding the 60-second HTTP timeout
 *   hang on no-internet WiFi networks.
 *
 *  FIX #6 — updateStudentStatus() uses studentCount global
 *   Removed the redundant first SD open just to read file size.
 *   Uses the global studentCount for bounds-checking, saving one
 *   SD open/close per card scan.
 *
 *  FIX #7 — bakTable lookup uses binary search
 *   buildBackupTable() now sorts the table by UID after loading.
 *   lookupBackupStatus() does a binary search instead of linear
 *   scan, reducing O(n²) → O(n log n) for 1900 students.
 *
 *  FIX #8 — displayIdle() not called in captive portal mode
 *   The idle display timer now gates on !isCaptivePortal.
 *
 *  FIX #9 — Queue-blocks-whitelist logic relaxed
 *   A non-empty queue no longer permanently blocks whitelist
 *   refresh.  If the queue is non-empty the refresh is deferred,
 *   but an upload attempt is triggered instead.  After a
 *   successful upload the normal refresh schedule resumes.
 *
 *  CHANGE — WHITELIST_RETRY_MS added (15 min)
 *   Separate interval for retrying a failed fetch vs. the normal
 *   6-hour refresh, so failures recover faster without hammering
 *   the server every loop iteration.
 *
 *  FIX #14 — retryDue fired on elapsed time alone
 *   retryDue only checked "time since last ATTEMPT", not whether
 *   that attempt succeeded. A SUCCESSFUL fetch still re-triggered
 *   a full whitelist re-download every WHITELIST_RETRY_MS (15 min)
 *   forever, instead of waiting the intended 6-hour refresh window.
 *   Added lastWhitelistFetchFailed; retryDue now only fires early
 *   when there's never been an attempt, or the last one failed.
 *
 *  FIX #15 — no way back from an accidental setup-mode trigger
 *   A false/accidental BTN_HOLD_LONG dropped the device into the
 *   WiFi setup captive portal with no way out except a manual
 *   restart, even when a working WiFi network was already saved.
 *   Added exitCaptivePortal(): the same long-hold gesture, while
 *   already in setup mode, now cancels it and reconnects to the
 *   previously saved network — but only if one is actually saved,
 *   so a genuine first-time setup can't be cancelled dead-ended.
 *
 * ============================================================
 *
 * PIN SUMMARY
 *  MFRC522 (VSPI):  MOSI=23  MISO=19  SCK=18  SS=5   RST=4
 *  SD Card (HSPI):  MOSI=25  MISO=26  SCK=14  CS=27
 *  OLED + DS3231:   SDA=21  SCL=22  (I2C)
 *  LCD 16x2 (I2C):  SDA=21  SCL=22  addr 0x27
 *  Buzzer:          GPIO 12
 *  LED Green (IN):  GPIO 2
 *  LED Red  (OUT):  GPIO 15
 *  Multi Button:    GPIO 13  (active-LOW, internal pull-up)
 *
 * Required libraries:
 *  LiquidCrystal_I2C, Adafruit SSD1306, Adafruit GFX,
 *  MFRC522, RTClib, ArduinoJson, NTPClient, SD (esp32 built-in)
 * ============================================================
 */

// ============================================================
// INCLUDES
// ============================================================
#include <WiFi.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <WiFiClientSecure.h>
#include <SD.h>
#include <SPI.h>
#include <ArduinoJson.h>
#include <MFRC522.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <RTClib.h>
#include <WiFiUDP.h>
#include <NTPClient.h>
#include <LiquidCrystal_I2C.h>
#include <Ticker.h>

// Trusted roots for Cloudflare and Google (from the Mozilla CA list)
static const char ROOT_CAS[] PROGMEM = R"PEM(
-----BEGIN CERTIFICATE-----
MIIFVzCCAz+gAwIBAgINAgPlk28xsBNJiGuiFzANBgkqhkiG9w0BAQwFADBHMQsw
CQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2VzIExMQzEU
MBIGA1UEAxMLR1RTIFJvb3QgUjEwHhcNMTYwNjIyMDAwMDAwWhcNMzYwNjIyMDAw
MDAwWjBHMQswCQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZp
Y2VzIExMQzEUMBIGA1UEAxMLR1RTIFJvb3QgUjEwggIiMA0GCSqGSIb3DQEBAQUA
A4ICDwAwggIKAoICAQC2EQKLHuOhd5s73L+UPreVp0A8of2C+X0yBoJx9vaMf/vo
27xqLpeXo4xL+Sv2sfnOhB2x+cWX3u+58qPpvBKJXqeqUqv4IyfLpLGcY9vXmX7w
Cl7raKb0xlpHDU0QM+NOsROjyBhsS+z8CZDfnWQpJSMHobTSPS5g4M/SCYe7zUjw
TcLCeoiKu7rPWRnWr4+wB7CeMfGCwcDfLqZtbBkOtdh+JhpFAz2weaSUKK0Pfybl
qAj+lug8aJRT7oM6iCsVlgmy4HqMLnXWnOunVmSPlk9orj2XwoSPwLxAwAtcvfaH
szVsrBhQf4TgTM2S0yDpM7xSma8ytSmzJSq0SPly4cpk9+aCEI3oncKKiPo4Zor8
Y/kB+Xj9e1x3+naH+uzfsQ55lVe0vSbv1gHR6xYKu44LtcXFilWr06zqkUspzBmk
MiVOKvFlRNACzqrOSbTqn3yDsEB750Orp2yjj32JgfpMpf/VjsPOS+C12LOORc92
wO1AK/1TD7Cn1TsNsYqiA94xrcx36m97PtbfkSIS5r762DL8EGMUUXLeXdYWk70p
aDPvOmbsB4om3xPXV2V4J95eSRQAogB/mqghtqmxlbCluQ0WEdrHbEg8QOB+DVrN
VjzRlwW5y0vtOUucxD/SVRNuJLDWcfr0wbrM7Rv1/oFB2ACYPTrIrnqYNxgFlQID
AQABo0IwQDAOBgNVHQ8BAf8EBAMCAYYwDwYDVR0TAQH/BAUwAwEB/zAdBgNVHQ4E
FgQU5K8rJnEaK0gnhS9SZizv8IkTcT4wDQYJKoZIhvcNAQEMBQADggIBAJ+qQibb
C5u+/x6Wki4+omVKapi6Ist9wTrYggoGxval3sBOh2Z5ofmmWJyq+bXmYOfg6LEe
QkEzCzc9zolwFcq1JKjPa7XSQCGYzyI0zzvFIoTgxQ6KfF2I5DUkzps+GlQebtuy
h6f88/qBVRRiClmpIgUxPoLW7ttXNLwzldMXG+gnoot7TiYaelpkttGsN/H9oPM4
7HLwEXWdyzRSjeZ2axfG34arJ45JK3VmgRAhpuo+9K4l/3wV3s6MJT/KYnAK9y8J
ZgfIPxz88NtFMN9iiMG1D53Dn0reWVlHxYciNuaCp+0KueIHoI17eko8cdLiA6Ef
MgfdG+RCzgwARWGAtQsgWSl4vflVy2PFPEz0tv/bal8xa5meLMFrUKTX5hgUvYU/
Z6tGn6D/Qqc6f1zLXbBwHSs09dR2CQzreExZBfMzQsNhFRAbd03OIozUhfJFfbdT
6u9AWpQKXCBfTkBdYiJ23//OYb2MI3jSNwLgjt7RETeJ9r/tSQdirpLsQBqvFAnZ
0E6yove+7u7Y/9waLd64NnHi/Hm3lCXRSHNboTXns5lndcEZOitHTtNCjv0xyBZm
2tIMPNuzjsmhDYAPexZ3FL//2wmUspO8IFgV6dtxQ/PeEMMA3KgqlbbC1j+Qa3bb
bP6MvPJwNQzcmRk13NfIRmPVNnGuV/u3gm3c
-----END CERTIFICATE-----
-----BEGIN CERTIFICATE-----
MIICCTCCAY6gAwIBAgINAgPlwGjvYxqccpBQUjAKBggqhkjOPQQDAzBHMQswCQYD
VQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2VzIExMQzEUMBIG
A1UEAxMLR1RTIFJvb3QgUjQwHhcNMTYwNjIyMDAwMDAwWhcNMzYwNjIyMDAwMDAw
WjBHMQswCQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2Vz
IExMQzEUMBIGA1UEAxMLR1RTIFJvb3QgUjQwdjAQBgcqhkjOPQIBBgUrgQQAIgNi
AATzdHOnaItgrkO4NcWBMHtLSZ37wWHO5t5GvWvVYRg1rkDdc/eJkTBa6zzuhXyi
QHY7qca4R9gq55KRanPpsXI5nymfopjTX15YhmUPoYRlBtHci8nHc8iMai/lxKvR
HYqjQjBAMA4GA1UdDwEB/wQEAwIBhjAPBgNVHRMBAf8EBTADAQH/MB0GA1UdDgQW
BBSATNbrdP9JNqPV2Py1PsVq8JQdjDAKBggqhkjOPQQDAwNpADBmAjEA6ED/g94D
9J+uHXqnLrmvT/aDHQ4thQEd0dlq7A/Cr8deVl5c1RxYIigL9zC2L7F8AjEA8GE8
p/SgguMh1YQdc4acLa/KNJvxn7kjNuK8YAOdgLOaVsjh4rsUecrNIdSUtUlD
-----END CERTIFICATE-----
-----BEGIN CERTIFICATE-----
MIIFazCCA1OgAwIBAgIRAIIQz7DSQONZRGPgu2OCiwAwDQYJKoZIhvcNAQELBQAw
TzELMAkGA1UEBhMCVVMxKTAnBgNVBAoTIEludGVybmV0IFNlY3VyaXR5IFJlc2Vh
cmNoIEdyb3VwMRUwEwYDVQQDEwxJU1JHIFJvb3QgWDEwHhcNMTUwNjA0MTEwNDM4
WhcNMzUwNjA0MTEwNDM4WjBPMQswCQYDVQQGEwJVUzEpMCcGA1UEChMgSW50ZXJu
ZXQgU2VjdXJpdHkgUmVzZWFyY2ggR3JvdXAxFTATBgNVBAMTDElTUkcgUm9vdCBY
MTCCAiIwDQYJKoZIhvcNAQEBBQADggIPADCCAgoCggIBAK3oJHP0FDfzm54rVygc
h77ct984kIxuPOZXoHj3dcKi/vVqbvYATyjb3miGbESTtrFj/RQSa78f0uoxmyF+
0TM8ukj13Xnfs7j/EvEhmkvBioZxaUpmZmyPfjxwv60pIgbz5MDmgK7iS4+3mX6U
A5/TR5d8mUgjU+g4rk8Kb4Mu0UlXjIB0ttov0DiNewNwIRt18jA8+o+u3dpjq+sW
T8KOEUt+zwvo/7V3LvSye0rgTBIlDHCNAymg4VMk7BPZ7hm/ELNKjD+Jo2FR3qyH
B5T0Y3HsLuJvW5iB4YlcNHlsdu87kGJ55tukmi8mxdAQ4Q7e2RCOFvu396j3x+UC
B5iPNgiV5+I3lg02dZ77DnKxHZu8A/lJBdiB3QW0KtZB6awBdpUKD9jf1b0SHzUv
KBds0pjBqAlkd25HN7rOrFleaJ1/ctaJxQZBKT5ZPt0m9STJEadao0xAH0ahmbWn
OlFuhjuefXKnEgV4We0+UXgVCwOPjdAvBbI+e0ocS3MFEvzG6uBQE3xDk3SzynTn
jh8BCNAw1FtxNrQHusEwMFxIt4I7mKZ9YIqioymCzLq9gwQbooMDQaHWBfEbwrbw
qHyGO0aoSCqI3Haadr8faqU9GY/rOPNk3sgrDQoo//fb4hVC1CLQJ13hef4Y53CI
rU7m2Ys6xt0nUW7/vGT1M0NPAgMBAAGjQjBAMA4GA1UdDwEB/wQEAwIBBjAPBgNV
HRMBAf8EBTADAQH/MB0GA1UdDgQWBBR5tFnme7bl5AFzgAiIyBpY9umbbjANBgkq
hkiG9w0BAQsFAAOCAgEAVR9YqbyyqFDQDLHYGmkgJykIrGF1XIpu+ILlaS/V9lZL
ubhzEFnTIZd+50xx+7LSYK05qAvqFyFWhfFQDlnrzuBZ6brJFe+GnY+EgPbk6ZGQ
3BebYhtF8GaV0nxvwuo77x/Py9auJ/GpsMiu/X1+mvoiBOv/2X/qkSsisRcOj/KK
NFtY2PwByVS5uCbMiogziUwthDyC3+6WVwW6LLv3xLfHTjuCvjHIInNzktHCgKQ5
ORAzI4JMPJ+GslWYHb4phowim57iaztXOoJwTdwJx4nLCgdNbOhdjsnvzqvHu7Ur
TkXWStAmzOVyyghqpZXjFaH3pO3JLF+l+/+sKAIuvtd7u+Nxe5AW0wdeRlN8NwdC
jNPElpzVmbUq4JUagEiuTDkHzsxHpFKVK7q4+63SM1N95R1NbdWhscdCb+ZAJzVc
oyi3B43njTOQ5yOf+1CceWxG1bQVs5ZufpsMljq4Ui0/1lvh+wjChP4kqKOJ2qxq
4RgqsahDYVvTH9w7jXbyLeiNdd8XM2w9U/t7y0Ff/9yi0GE44Za4rF2LN9d11TPA
mRGunUHBcnWEvgJBQl9nJEiU0Zsnvgc/ubhPgXRR4Xq37Z0j4r7g1SgEEzwxA57d
emyPxgcYxn/eR44/KJ4EBs+lVDR3veyJm+kXQ99b21/+jh5Xos1AnX5iItreGCc=
-----END CERTIFICATE-----
-----BEGIN CERTIFICATE-----
MIICGzCCAaGgAwIBAgIQQdKd0XLq7qeAwSxs6S+HUjAKBggqhkjOPQQDAzBPMQsw
CQYDVQQGEwJVUzEpMCcGA1UEChMgSW50ZXJuZXQgU2VjdXJpdHkgUmVzZWFyY2gg
R3JvdXAxFTATBgNVBAMTDElTUkcgUm9vdCBYMjAeFw0yMDA5MDQwMDAwMDBaFw00
MDA5MTcxNjAwMDBaME8xCzAJBgNVBAYTAlVTMSkwJwYDVQQKEyBJbnRlcm5ldCBT
ZWN1cml0eSBSZXNlYXJjaCBHcm91cDEVMBMGA1UEAxMMSVNSRyBSb290IFgyMHYw
EAYHKoZIzj0CAQYFK4EEACIDYgAEzZvVn4CDCuwJSvMWSj5cz3es3mcFDR0HttwW
+1qLFNvicWDEukWVEYmO6gbf9yoWHKS5xcUy4APgHoIYOIvXRdgKam7mAHf7AlF9
ItgKbppbd9/w+kHsOdx1ymgHDB/qo0IwQDAOBgNVHQ8BAf8EBAMCAQYwDwYDVR0T
AQH/BAUwAwEB/zAdBgNVHQ4EFgQUfEKWrt5LSDv6kviejM9ti6lyN5UwCgYIKoZI
zj0EAwMDaAAwZQIwe3lORlCEwkSHRhtFcP9Ymd70/aTSVaYgLXTWNLxBo1BfASdW
tL4ndQavEi51mI38AjEAi/V3bNTIZargCyzuFJ0nN6T5U6VR5CmD1/iQMVtCnwr1
/q4AaOeMSQ+2b1tbFfLn
-----END CERTIFICATE-----
-----BEGIN CERTIFICATE-----
MIIF3TCCA8WgAwIBAgIIeyyb0xaAMpkwDQYJKoZIhvcNAQELBQAwfDELMAkGA1UE
BhMCVVMxDjAMBgNVBAgMBVRleGFzMRAwDgYDVQQHDAdIb3VzdG9uMRgwFgYDVQQK
DA9TU0wgQ29ycG9yYXRpb24xMTAvBgNVBAMMKFNTTC5jb20gUm9vdCBDZXJ0aWZp
Y2F0aW9uIEF1dGhvcml0eSBSU0EwHhcNMTYwMjEyMTczOTM5WhcNNDEwMjEyMTcz
OTM5WjB8MQswCQYDVQQGEwJVUzEOMAwGA1UECAwFVGV4YXMxEDAOBgNVBAcMB0hv
dXN0b24xGDAWBgNVBAoMD1NTTCBDb3Jwb3JhdGlvbjExMC8GA1UEAwwoU1NMLmNv
bSBSb290IENlcnRpZmljYXRpb24gQXV0aG9yaXR5IFJTQTCCAiIwDQYJKoZIhvcN
AQEBBQADggIPADCCAgoCggIBAPkP3aMrfcvQKv7sZ4Wm5y4bunfh4/WvpOz6Sl2R
xFdHaxh3a3by/ZPkPQ/CFp4LZsNWlJ4Xg4XOVu/yFv0AYvUiCVToZRdOQbngT0aX
qhvIuG5iXmmxX9sqAn78bMrzQdjt0Oj8P2FI7bADFB0QDksZ4LtO7IZl/zbzXmcC
C52GVWH9ejjt/uIZALdvoVBidXQ8oPrIJZK0bnoix/geoeOy3ZExqysdBP+lSgQ3
6YWkMyv94tZVNHwZpEpox7Ko07fKoZOI68GXvIz5HdkihCR0xwQ9aqkpk8zruFvh
/l8lqjRYyMEjVJ0bmBHDOJx+PYZspQ9AhnwC9FwCTyjLrnGfDzrIM/4RJTXq/LrF
YD3ZfBjVsqnTdXgDciLKOsMf7yzlLqn6niy2UUb9rwPW6mBo6oUWNmuF6R7As93E
JNyAKoFBbZQ+yODJgUEAnl6/f8UImKIYLEJAs/lvOCdLToD0PYFH4Ih86hzOtXVc
US4cK38acijnALXRdMbX5J+tB5O2UzU1/Dfkw/ZdFr4hc96SCvigY2q8lpJqPvi8
ZVWb3vUNiSYE/CUapiVpy8JtynziWV+XrOvvLsi81xtZPCvM8hnIk2snYxnP/Okm
+Mpxm3+T/jRnhE6Z6/yzeAkzcLpmpnbtG3PrGqUNxCITIJRWCk4sbE6x/c+cCbqi
M+2HAgMBAAGjYzBhMB0GA1UdDgQWBBTdBAkHovV6fVJTEpKV7jiAJQ2mWTAPBgNV
HRMBAf8EBTADAQH/MB8GA1UdIwQYMBaAFN0ECQei9Xp9UlMSkpXuOIAlDaZZMA4G
A1UdDwEB/wQEAwIBhjANBgkqhkiG9w0BAQsFAAOCAgEAIBgRlCn7Jp0cHh5wYfGV
cpNxJK1ok1iOMq8bs3AD/CUrdIWQPXhq9LmLpZc7tRiRux6n+UBbkflVma8eEdBc
Hadm47GUBwwyOabqG7B52B2ccETjit3E+ZUfijhDPwGFpUenPUayvOUiaPd7nNgs
PgohyC0zrL/FgZkxdMF1ccW+sfAjRfSda/wZY52jvATGGAslu1OJD7OAUN5F7kR/
q5R4ZJjT9ijdh9hwZXT7DrkT66cPYakylszeu+1jTBi7qUD3oFRuIIhxdRjqerQ0
cuAjJ3dctpDqhiVAq+8zD8ufgr6iIPv2tS0a5sKFsXQP+8hlAqRSAUfdSSLBv9jr
a6x+3uxjMxW3IwiPxg+NQVrdjsW5j+VFP3jbutIbQLH+cU0/4IGiul607BXgk90I
H37hVZkLId6Tngr75qNJvTYw/ud3sqB1l7UtgYgXZSD32pAAn8lSzDLKNXz1PQ/Y
K9f1JmzJBjSWFupwWRoyeXkLtoh/D1JIPb9s2KJELtFOt3JY04kTlf5Eq/jXixtu
nLwsoFvVagCvXzfh1foQC5ichucmj87w7G6KVwuA406ywKBjYZC6VWg3dGq2ktuf
oYYitmUnDuy2n0Jg5GfCtdpBC8TTi2EbvPofkSvXRAdeuims2cXp71NIWuuA8ShY
Ic2wBlX7Jz9TkHCpBB5XJ7k=
-----END CERTIFICATE-----
-----BEGIN CERTIFICATE-----
MIICjTCCAhSgAwIBAgIIdebfy8FoW6gwCgYIKoZIzj0EAwIwfDELMAkGA1UEBhMC
VVMxDjAMBgNVBAgMBVRleGFzMRAwDgYDVQQHDAdIb3VzdG9uMRgwFgYDVQQKDA9T
U0wgQ29ycG9yYXRpb24xMTAvBgNVBAMMKFNTTC5jb20gUm9vdCBDZXJ0aWZpY2F0
aW9uIEF1dGhvcml0eSBFQ0MwHhcNMTYwMjEyMTgxNDAzWhcNNDEwMjEyMTgxNDAz
WjB8MQswCQYDVQQGEwJVUzEOMAwGA1UECAwFVGV4YXMxEDAOBgNVBAcMB0hvdXN0
b24xGDAWBgNVBAoMD1NTTCBDb3Jwb3JhdGlvbjExMC8GA1UEAwwoU1NMLmNvbSBS
b290IENlcnRpZmljYXRpb24gQXV0aG9yaXR5IEVDQzB2MBAGByqGSM49AgEGBSuB
BAAiA2IABEVuqVDEpiM2nl8ojRfLliJkP9x6jh3MCLOicSS6jkm5BBtHllirLZXI
7Z4INcgn64mMU1jrYor+8FsPazFSY0E7ic3s7LaNGdM0B9y7xgZ/wkWV7Mt/qCPg
CemB+vNH06NjMGEwHQYDVR0OBBYEFILRhXMw5zUE044CkvvlpNHEIejNMA8GA1Ud
EwEB/wQFMAMBAf8wHwYDVR0jBBgwFoAUgtGFczDnNQTTjgKS++Wk0cQh6M0wDgYD
VR0PAQH/BAQDAgGGMAoGCCqGSM49BAMCA2cAMGQCMG/n61kRpGDPYbCWe+0F+S8T
kdzt5fxQaxFGRrMcIQBiu77D5+jNB5n5DQtdcj7EqgIwH7y6C+IwJPt8bYBVCpk+
gA0z5Wajs6O7pdWLjwkspl1+4vAHCGht0nxpbl/f5Wpl
-----END CERTIFICATE-----
-----BEGIN CERTIFICATE-----
MIIFiTCCA3GgAwIBAgIQb77arXO9CEDii02+1PdbkTANBgkqhkiG9w0BAQsFADBO
MQswCQYDVQQGEwJVUzEYMBYGA1UECgwPU1NMIENvcnBvcmF0aW9uMSUwIwYDVQQD
DBxTU0wuY29tIFRMUyBSU0EgUm9vdCBDQSAyMDIyMB4XDTIyMDgyNTE2MzQyMloX
DTQ2MDgxOTE2MzQyMVowTjELMAkGA1UEBhMCVVMxGDAWBgNVBAoMD1NTTCBDb3Jw
b3JhdGlvbjElMCMGA1UEAwwcU1NMLmNvbSBUTFMgUlNBIFJvb3QgQ0EgMjAyMjCC
AiIwDQYJKoZIhvcNAQEBBQADggIPADCCAgoCggIBANCkCXJPQIgSYT41I57u9nTP
L3tYPc48DRAokC+X94xI2KDYJbFMsBFMF3NQ0CJKY7uB0ylu1bUJPiYYf7ISf5OY
t6/wNr/y7hienDtSxUcZXXTzZGbVXcdotL8bHAajvI9AI7YexoS9UcQbOcGV0ins
S657Lb85/bRi3pZ7QcacoOAGcvvwB5cJOYF0r/c0WRFXCsJbwST0MXMwgsadugL3
PnxEX4MN8/HdIGkWCVDi1FW24IBydm5MR7d1VVm0U3TZlMZBrViKMWYPHqIbKUBO
L9975hYsLfy/7PO0+r4Y9ptJ1O4Fbtk085zx7AGL0SDGD6C1vBdOSHtRwvzpXGk3
R2azaPgVKPC506QVzFpPulJwoxJF3ca6TvvC0PeoUidtbnm1jPx7jMEWTO6Af77w
dr5BUxIzrlo4QqvXDz5BjXYHMtWrifZOZ9mxQnUjbvPNQrL8VfVThxc7wDNY8VLS
+YCk8OjwO4s4zKTGkH8PnP2L0aPP2oOnaclQNtVcBdIKQXTbYxE3waWglksejBYS
d66UNHsef8JmAOSqg+qKkK3ONkRN0VHpvB/zagX9wHQfJRlAUW7qglFA35u5CCoG
AtUjHBPW6dvbxrB6y3snm/vg1UYk7RBLY0ulBY+6uB0rpvqR4pJSvezrZ5dtmi2f
gTIFZzL7SAg/2SW4BCUvAgMBAAGjYzBhMA8GA1UdEwEB/wQFMAMBAf8wHwYDVR0j
BBgwFoAU+y437uOEeicuzRk1sTN8/9REQrkwHQYDVR0OBBYEFPsuN+7jhHonLs0Z
NbEzfP/UREK5MA4GA1UdDwEB/wQEAwIBhjANBgkqhkiG9w0BAQsFAAOCAgEAjYlt
hEUY8U+zoO9opMAdrDC8Z2awms22qyIZZtM7QbUQnRC6cm4pJCAcAZli05bg4vsM
QtfhWsSWTVTNj8pDU/0quOr4ZcoBwq1gaAafORpR2eCNJvkLTqVTJXojpBzOCBvf
R4iyrT7gJ4eLSYwfqUdYe5byiB0YrrPRpgqU+tvT5TgKa3kSM/tKWTcWQA673vWJ
DPFs0/dRa1419dvAJuoSc06pkZCmF8NsLzjUo3KUQyxi4U5cMj29TH0ZR6LDSeeW
P4+a0zvkEdiLA9z2tmBVGKaBUfPhqBVq6+AL8BQx1rmMRTqoENjwuSfr98t67wVy
lrXEj5ZzxOhWc5y8aVFjvO9nHEMaX3cZHxj4HCUp+UmZKbaSPaKDN7EgkaibMOlq
bLQjk2UEqxHzDh1TJElTHaE/nUiSEeJ9DU/1172iWD54nR4fK/4huxoTtrEoZP2w
AgDHbICivRZQIA9ygV/MlP+7mea6kMvq+cYMwq7FGc4zoWtcu358NFcXrfA/rs3q
r5nsLFR+jM4uElZI7xc7P0peYNLcdDa8pUNjyw9bowJWCZ4kLOGGgYz+qxcs+sji
Mho6/4UIyYOf8kpIEFR3N+2ivEC+5BB09+Rbu7nzifmPQdjH5FCQNYA+HLhNkNPU
98OwoX6EyneSMSy4kLGCenROmxMmtNVQZlR4rmA=
-----END CERTIFICATE-----
-----BEGIN CERTIFICATE-----
MIICOjCCAcCgAwIBAgIQFAP1q/s3ixdAW+JDsqXRxDAKBggqhkjOPQQDAzBOMQsw
CQYDVQQGEwJVUzEYMBYGA1UECgwPU1NMIENvcnBvcmF0aW9uMSUwIwYDVQQDDBxT
U0wuY29tIFRMUyBFQ0MgUm9vdCBDQSAyMDIyMB4XDTIyMDgyNTE2MzM0OFoXDTQ2
MDgxOTE2MzM0N1owTjELMAkGA1UEBhMCVVMxGDAWBgNVBAoMD1NTTCBDb3Jwb3Jh
dGlvbjElMCMGA1UEAwwcU1NMLmNvbSBUTFMgRUNDIFJvb3QgQ0EgMjAyMjB2MBAG
ByqGSM49AgEGBSuBBAAiA2IABEUpNXP6wrgjzhR9qLFNoFs27iosU8NgCTWyJGYm
acCzldZdkkAZDsalE3D07xJRKF3nzL35PIXBz5SQySvOkkJYWWf9lCcQZIxPBLFN
SeR7T5v15wj4A4j3p8OSSxlUgaNjMGEwDwYDVR0TAQH/BAUwAwEB/zAfBgNVHSME
GDAWgBSJjy+j6CugFFR781a4Jl9nOAuc0DAdBgNVHQ4EFgQUiY8vo+groBRUe/NW
uCZfZzgLnNAwDgYDVR0PAQH/BAQDAgGGMAoGCCqGSM49BAMDA2gAMGUCMFXjIlbp
15IkWE8elDIPDAI2wv2sdDJO4fscgIijzPvX6yv/N33w7deedWo1dlJF4AIxAMeN
b0Igj762TVntd00pxCAgRWSGOlDGxK0tk/UYfXLtqc/ErFc2KAhl3zx5Zn6g6g==
-----END CERTIFICATE-----
)PEM";

struct StudentRec;
struct QueueRec;

// ============================================================
// DEBUG
// ============================================================
#define DEBUG_STATUS true
#define DLOG(msg)  if(DEBUG_STATUS) Serial.println(String("[DBG] ") + msg)
#define DLOGF(...) if(DEBUG_STATUS) { char _b[128]; snprintf(_b,sizeof(_b),__VA_ARGS__); Serial.println(String("[DBG] ") + _b); }

// ============================================================
// CONFIGURATION
// ============================================================
String scriptUrl    = "https://script.google.com/macros/s/YOUR_DEPLOYMENT_ID/exec";
String deviceApiKey = "YOUR_DEVICE_API_KEY";
const char* deviceId     = "ESP32-001";

const long  NTP_UTC_OFFSET_SEC  = 8 * 3600;
const int   NTP_UPDATE_INTERVAL = 60000;

// ---- SD file paths (8.3 names for FAT32) ----
#define FILE_WHITELIST   "/wl.bin"
#define FILE_QUEUE       "/q.bin"
#define FILE_QUEUE_TMP   "/qtmp.bin"
#define FILE_WL_TMP      "/wltmp.bin"
#define FILE_WL_BAK      "/wlbak.bin"
#define FILE_SORT_TMP    "/srttmp.bin"
#define FILE_WIFI_CFG    "/wifi.cfg"
#define FILE_RTC_CFG     "/rtc.cfg"
#define FILE_API_CFG     "/api.cfg"

#define RECORD_SIZE      144
#define MAX_QUEUE_RECS   5000
#define UPLOAD_BATCH     25     // records per request, keeps RAM use small
#define FILE_AP_CFG      "/ap.cfg"
#define QUEUE_REC_SIZE   146

#define SD_CS_PIN        27


#define CAPTIVE_PORTAL_SSID     "RFID Attendance Setup"

const unsigned long PORTAL_TIMEOUT        = 300000UL;
const unsigned long SCAN_COOLDOWN         = 3000;
const unsigned long UPLOAD_IDLE_MS        = 60000;
const unsigned long UPLOAD_RETRY_MS       = 30000;
const unsigned long SAFETY_DUMP_MS        = 300000UL;
const unsigned long WHITELIST_REFRESH_MS  = 6UL * 3600UL * 1000UL;
const unsigned long WHITELIST_RETRY_MS    = 15UL * 60UL * 1000UL;  // FIX #3: retry interval for failed fetches
const unsigned long INTERNET_CHECK_MS     = 90000UL;               // FIX #2: independent internet recheck
const unsigned long INTERNET_CHECK_FAST_MS = 5000UL;                // FIX #11: faster recheck while queue pending
const unsigned long WIFI_RECONNECT_MS     = 10000;
const unsigned long WIFI_OFFLINE_CONFIRM_MS = 3000UL;               // FIX #12: debounce before declaring WiFi lost
const unsigned long UPLOAD_TIMEOUT_MS     = 60000UL;

// ---- Button timing ----
const unsigned long BTN_DEBOUNCE_MS  = 30;
const unsigned long BTN_LONG_HOLD_MS = 3000;   // hold = setup portal
const unsigned long BTN_PRESS_GAP_MS = 1500;   // pause that ends a press sequence

// ============================================================
// PIN MAPPING
// ============================================================
#define RST_PIN         4
#define SS_PIN          5
#define BUZZER_PIN     12
#define LED_GREEN_PIN   2
#define LED_RED_PIN    15
#define BTN_PIN        13

#define SD_SCK_PIN     14
#define SD_MISO_PIN    26
#define SD_MOSI_PIN    25

#define LCD_ADDR        0x27
#define LCD_COLS        16
#define LCD_ROWS         2

#define SCREEN_WIDTH   128
#define SCREEN_HEIGHT   64

// ===== GLOBAL OBJECTS AND VARIABLES =====
MFRC522 mfrc522(SS_PIN, RST_PIN);
SPIClass hspi(HSPI);
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);
LiquidCrystal_I2C lcd(LCD_ADDR, LCD_COLS, LCD_ROWS);
RTC_DS3231 rtc;
WiFiUDP ntpUDP;
NTPClient timeClient(ntpUDP, "pool.ntp.org", NTP_UTC_OFFSET_SEC, NTP_UPDATE_INTERVAL);
WebServer server(80);

const uint32_t      RTC_ROLLBACK_TOLERANCE_SEC = 300;
const unsigned long SOFTCLOCK_RESYNC_MS = 30UL * 60UL * 1000UL;

String ssid, password, lastCardUID;

bool sdReady = false, hasInternet = false, testMode = false;
bool rtcAvailable = false, rtcTrusted = false, rtcSynced = false;
bool useSoftClock = false;
bool uploadPending = false, uploadPaused = false, isUploading = false;
bool isCaptivePortal = false, wasOffline = false;
bool lastWhitelistFetchFailed = false;

int studentCount = 0, queueCount = 0;
String apPassword;               // random per device, stored on SD
bool lastUploadFailed = false;

uint32_t lastGoodLocal = 0, softClockEpoch = 0;

unsigned long lastInternetCheck = 0, lastFloorSave = 0;
unsigned long softClockMillis = 0, lastSoftClockResync = 0;
unsigned long uploadingStartMs = 0, lastUploadAttempt = 0, lastBatchUpload = 0;
unsigned long lastScanTime = 0, scanResultUntil = 0;
unsigned long portalStartTime = 0, disconnectSince = 0, wifiLostAt = 0;
unsigned long lastWhitelistRefresh = 0, lastWhitelistAttempt = 0;

// ============================================================
// STRUCTS
// ============================================================
struct __attribute__((packed)) StudentRec {
  char     cardUID[10];
  char     studentId[32];
  char     name[64];
  char     cls[32];
  uint8_t  lastStatus;
  uint32_t lastTs;
  uint8_t  reserved;
};
static_assert(sizeof(StudentRec) == RECORD_SIZE, "StudentRec size mismatch");

struct __attribute__((packed)) QueueRec {
  uint32_t timestamp;
  char     cardUID[10];
  char     studentId[32];
  char     name[64];
  char     cls[32];
  uint8_t  status;
  uint8_t  reserved[3];
};
static_assert(sizeof(QueueRec) == QUEUE_REC_SIZE, "QueueRec size mismatch");

// ============================================================
// BUTTON STATE MACHINE
// ============================================================
enum BtnEvent { BTN_NONE, BTN_SINGLE, BTN_DOUBLE, BTN_TRIPLE, BTN_QUAD, BTN_HOLD_LONG, BTN_HOLD_CLICK };

// Sampled every 10 ms by a timer, so presses are not lost while the
// main loop is busy with the network.
struct BtnState {
  volatile int  count = 0;
  volatile bool longFired = false;
  volatile bool down = false;
  volatile unsigned long downAt = 0, upAt = 0;
  uint8_t stable = 0;

  void sample() {
    bool raw = (digitalRead(BTN_PIN) == LOW);
    if (raw == down) { stable = 0; }
    else if (++stable >= BTN_DEBOUNCE_MS / 10) {
      stable = 0; down = raw;
      if (down) downAt = millis();
      else { if (!longFired) count++; longFired = false; upAt = millis(); }
    }
  }

  BtnEvent poll() {
    if (down && !longFired && millis() - downAt >= BTN_LONG_HOLD_MS) {
      longFired = true; count = 0;
      return BTN_HOLD_LONG;
    }
    if (down || count == 0 || millis() - upAt < BTN_PRESS_GAP_MS) return BTN_NONE;
    int c = count; count = 0;
    switch (c) {
      case 1:  return BTN_SINGLE;
      case 2:  return BTN_DOUBLE;
      case 3:  return BTN_TRIPLE;
      case 4:  return BTN_QUAD;
      case 5:  return BTN_HOLD_CLICK;   // force upload
      default: return BTN_NONE;
    }
  }
} btn;

Ticker btnTicker;
void sampleButton() { btn.sample(); }

// ============================================================
// TONE HELPERS
// ============================================================
void tone_(int freq, int dur) {
  if (freq <= 0) { delay(dur); return; }
  digitalWrite(BUZZER_PIN, HIGH);
  delay(dur);
  digitalWrite(BUZZER_PIN, LOW);
}
void noTone_() { digitalWrite(BUZZER_PIN, LOW); }

// ============================================================
// SOUND EVENTS
// ============================================================
String        lastSound   = "none";
unsigned long lastSoundAt = 0;
void noteSound(const char* n) {
  lastSound = n; lastSoundAt = millis();
  Serial.printf("[BUZZ] %s\n", n);
}
void sndCardIn()      { noteSound("Card IN"); tone_(1800,80);  delay(50); tone_(2200,100); }
void sndCardOut()     { noteSound("Card OUT"); tone_(1200,180); }
void sndUnknownCard() { noteSound("Unknown card"); for(int i=0;i<3;i++){tone_(500,120);delay(80);} }
void sndUploadOK()    { noteSound("Upload OK"); tone_(800,80); delay(30); tone_(1200,80); delay(30); tone_(1800,150); }
void sndUploadFail()  { noteSound("Action failed"); tone_(1000,150); delay(50); tone_(600,250); }
void sndUploadRetry() { noteSound("Working"); tone_(1000,80); delay(60); tone_(1000,80); }
void sndUploadPaused()  { noteSound("Paused"); tone_(600,350); yield(); }
void sndUploadResumed() { noteSound("Resumed"); tone_(1600,80); delay(50); tone_(1800,100); }
void sndWiFiConnected() { noteSound("WiFi connected"); tone_(1000,100); delay(40); tone_(1600,150); }
void sndWiFiLost()      { noteSound("WiFi lost"); tone_(1200,150); delay(40); tone_(700,200); }
void sndAPMode()        { noteSound("Setup mode"); tone_(900,120); yield(); delay(80); tone_(900,120); yield(); delay(80); tone_(1400,200); yield(); }
void sndBootReady()     { noteSound("Boot ready"); tone_(800,100); delay(60); tone_(1100,100); delay(60); tone_(1600,200); }
void sndError()         { noteSound("Error"); for(int i=0;i<4;i++){tone_(400,250);yield();delay(100);yield();} }
void sndWhitelistRefreshed() { noteSound("List updated"); tone_(600,80);delay(30);tone_(900,80);delay(30);tone_(1200,80);delay(30);tone_(1600,200); }
void sndTestModeOn()  { noteSound("Test on"); tone_(1500,90); delay(50); tone_(1500,90); delay(50); tone_(2200,150); }
void sndTestModeOff() { noteSound("Test off"); tone_(900,150); delay(50); tone_(600,220); }

// ============================================================
// LED HELPERS
// ============================================================
void ledsOff() { digitalWrite(LED_GREEN_PIN,LOW); digitalWrite(LED_RED_PIN,LOW); }
void ledGreen(int ms) { ledsOff(); digitalWrite(LED_GREEN_PIN,HIGH); delay(ms); ledsOff(); }
void ledRed(int ms)   { ledsOff(); digitalWrite(LED_RED_PIN,  HIGH); delay(ms); ledsOff(); }

void ledBlink(int pin, int times, int onMs, int offMs) {
  for(int i=0;i<times;i++){
    ledsOff(); digitalWrite(pin,HIGH); delay(onMs); yield();
    digitalWrite(pin,LOW);
    if(i<times-1){delay(offMs);yield();}
  }
  ledsOff();
}
void ledAlternateBlink(int times, int ms) {
  for(int i=0;i<times;i++){
    ledsOff(); digitalWrite(LED_GREEN_PIN,HIGH); delay(ms); yield();
    ledsOff(); delay(30);
    digitalWrite(LED_RED_PIN,HIGH); delay(ms); yield();
    ledsOff(); delay(30);
  }
}

void ledCardIn()        { ledBlink(LED_GREEN_PIN,1,800,0); }
void ledCardOut()       { ledBlink(LED_RED_PIN,  1,800,0); }
void ledUnknownCard()   { ledBlink(LED_RED_PIN,  3,120,80); }
void ledUploadOK()      { ledBlink(LED_GREEN_PIN,2,200,150); }
void ledUploadFail()    { ledBlink(LED_RED_PIN,  2,200,150); }
void ledUploadPaused()  { ledAlternateBlink(3,200); }
void ledUploadResumed() { ledBlink(LED_GREEN_PIN,2,100,80); }
void ledWiFiConnected() { ledBlink(LED_GREEN_PIN,2,200,150); }
void ledWiFiLost()      { ledBlink(LED_RED_PIN,  1,600,0); }
void ledAPMode() {
  for(int i=0;i<2;i++){
    digitalWrite(LED_RED_PIN,HIGH); delay(200); ledsOff(); yield(); delay(60);
    digitalWrite(LED_GREEN_PIN,HIGH); delay(200); ledsOff(); yield(); delay(60);
  }
}
void ledBootReady() { ledBlink(LED_GREEN_PIN,1,300,0); }

// ============================================================
// LCD HELPER
// ============================================================
String truncate(const String& s, int maxChars) {
  if((int)s.length() <= maxChars) return s;
  return s.substring(0, maxChars-3) + "...";
}
void lcdPrint(const String& line0, const String& line1) {
  lcd.clear();
  lcd.setCursor(0,0); lcd.print(truncate(line0,LCD_COLS));
  lcd.setCursor(0,1); lcd.print(truncate(line1,LCD_COLS));
}

// ============================================================
// SD-BASED CONFIG
// ============================================================
void saveWiFiConfig(const char* s, const char* p) {
  SD.remove(FILE_WIFI_CFG);
  File f = SD.open(FILE_WIFI_CFG, FILE_WRITE);
  if (!f) { Serial.println("ERROR: cannot write " FILE_WIFI_CFG); return; }
  f.println(s); f.println(p);
  f.flush(); f.close();
  Serial.println("WiFi saved to SD: " + String(s));
}

void loadWiFiConfig() {
  if (!SD.exists(FILE_WIFI_CFG)) { Serial.println("No WiFi config on SD"); return; }
  File f = SD.open(FILE_WIFI_CFG, FILE_READ);
  if (!f) { Serial.println("ERROR: cannot read " FILE_WIFI_CFG); return; }
  ssid     = f.readStringUntil('\n'); ssid.trim();
  password = f.readStringUntil('\n'); password.trim();
  f.close();
  if (ssid.length() > 0) Serial.println("WiFi loaded from SD: " + ssid);
  else                    Serial.println("WiFi config empty on SD");
}

void saveRTCTimestamp(unsigned long ts) {
  SD.remove(FILE_RTC_CFG);
  File f = SD.open(FILE_RTC_CFG, FILE_WRITE);
  if (!f) { Serial.println("ERROR: cannot write " FILE_RTC_CFG); return; }
  f.println(ts); f.flush(); f.close();
  DLOGF("RTC timestamp saved to SD: %lu", ts);
}

unsigned long loadRTCTimestamp() {
  if (!SD.exists(FILE_RTC_CFG)) return 0;
  File f = SD.open(FILE_RTC_CFG, FILE_READ);
  if (!f) return 0;
  String line = f.readStringUntil('\n'); line.trim();
  f.close();
  unsigned long ts = strtoul(line.c_str(), nullptr, 10);
  DLOGF("RTC timestamp loaded from SD: %lu", ts);
  return ts;
}

// ============================================================
// INTERNET CHECK  (FIX #2)
// ============================================================
bool checkInternet() {
  if(WiFi.status() != WL_CONNECTED) return false;
  WiFiClientSecure cl; cl.setInsecure();
  HTTPClient http;
  if(!http.begin(cl,"https://clients3.google.com/generate_204")) return false;
  http.setTimeout(8000);
  int code = http.GET(); http.end();
  bool ok = (code==204||(code>=200&&code<400));
  DLOGF("checkInternet: code=%d ok=%d",code,ok);
  return ok;
}

// FIX #2: always stores result in hasInternet; call this anywhere
// you need a fresh internet check rather than reading the stale flag.
bool checkAndSetInternet() {
  hasInternet = checkInternet();
  lastInternetCheck = millis();
  return hasInternet;
}

// ============================================================
// RTC / TIME
// ============================================================
void clearRTCOSF() {
  Wire.beginTransmission(0x68); Wire.write(0x0F); Wire.endTransmission();
  Wire.requestFrom(0x68,1);
  if(Wire.available()){
    uint8_t reg = Wire.read(); reg &= ~(1<<7);
    Wire.beginTransmission(0x68); Wire.write(0x0F); Wire.write(reg); Wire.endTransmission();
    Serial.println("DS3231 OSF bit cleared");
  }
}

// FIX #15: is the DS3231 reading plausible right now?
bool rtcTimePlausible(const DateTime& t) {
  if(!t.isValid() || t.year() < 2024 || t.year() > 2099) return false;
  if(lastGoodLocal > 0 && t.unixtime() + RTC_ROLLBACK_TOLERANCE_SEC < lastGoodLocal) return false;
  return true;
}

// Keep the oscillator running on battery (clear EOSC, control reg 0x0E bit 7)
void enableRTCBatteryOscillator() {
  Wire.beginTransmission(0x68); Wire.write(0x0E); Wire.endTransmission();
  Wire.requestFrom(0x68,1);
  if(Wire.available()){
    uint8_t reg = Wire.read();
    if(reg & 0x80){
      Wire.beginTransmission(0x68); Wire.write(0x0E); Wire.write(reg & 0x7F); Wire.endTransmission();
      Serial.println("DS3231 battery oscillator was disabled - enabled");
    }
  }
}

// Call before using the clock for a record
void verifyRTC() {
  if(!rtcAvailable || !rtcTrusted) return;
  if(rtc.lostPower() || !rtcTimePlausible(rtc.now())){
    rtcTrusted = false; rtcSynced = false;
    Serial.println("DS3231 time no longer trusted - waiting for NTP");
  }
}

// Remember the newest trusted time, used to detect a clock that went backwards
void saveTimeFloor() {
  if(!rtcAvailable || !rtcTrusted) return;
  if(lastFloorSave != 0 && millis() - lastFloorSave < 60000UL) return;
  lastGoodLocal = rtc.now().unixtime();
  saveRTCTimestamp(lastGoodLocal);
  lastFloorSave = millis();
}

bool initRTC() {
  if(!rtc.begin()){ Serial.println("DS3231 not found"); return false; }
  enableRTCBatteryOscillator();

  lastGoodLocal = loadRTCTimestamp();
  bool lp = rtc.lostPower();
  DateTime t = rtc.now();
  rtcTrusted = !lp && rtcTimePlausible(t);
  rtcSynced  = false;

  Serial.printf("DS3231: %04d-%02d-%02d %02d:%02d:%02d  lostPower=%d  trusted=%d\n",
    t.year(), t.month(), t.day(), t.hour(), t.minute(), t.second(), lp, rtcTrusted);
  if(lp) Serial.println("DS3231 lost power - check/replace the coin cell");

  delay(500);
  return true;
}

// FIX #13: software-clock helpers (used only when no DS3231 is present)
void setSoftClock(uint32_t localEpoch) {
  softClockEpoch      = localEpoch;
  softClockMillis     = millis();
  useSoftClock        = true;
  lastSoftClockResync = millis();
  Serial.println("Software clock (NTP) set: local epoch " + String(localEpoch));
}

uint32_t softClockNowLocal() {
  return softClockEpoch + (uint32_t)((millis() - softClockMillis) / 1000UL);
}

// True if we have ANY usable time source right now — a physical DS3231,
// or a WiFi/NTP-derived software clock.
bool timeAvailable() {
  return (rtcAvailable && rtcTrusted) || useSoftClock;
}

// Current time as a DateTime, from whichever source is active.
DateTime getCurrentDateTime() {
  if(rtcAvailable && rtcTrusted)  return rtc.now();
  if(useSoftClock)  return DateTime(softClockNowLocal());
  return DateTime((uint32_t)0);
}

uint32_t getCurrentTimestamp() {
  if(!timeAvailable()) return 0;
  return getCurrentDateTime().unixtime() - NTP_UTC_OFFSET_SEC;
}

String getCurrentTimeStr() {
  if(!timeAvailable()) return "--:--:--";
  DateTime n = getCurrentDateTime();
  int h = n.hour();
  const char* ampm = (h>=12)?"PM":"AM";
  if(h==0) h=12; else if(h>12) h-=12;
  char b[12]; snprintf(b,sizeof(b),"%d:%02d %s",h,n.minute(),ampm);
  return String(b);
}

String getCurrentDateStr() {
  if(!timeAvailable()) return "--/--/----";
  DateTime n = getCurrentDateTime();
  char b[14]; snprintf(b,sizeof(b),"%04d-%02d-%02d",n.year(),n.month(),n.day());
  return String(b);
}

void syncRTCFromNTP() {
  if(WiFi.status() != WL_CONNECTED) return;
  lastSoftClockResync = millis();   // FIX #15: paces retries after failures too
  Serial.println("Checking internet before NTP sync...");
  // FIX #2: use checkAndSetInternet() so hasInternet is always current
  if(!checkAndSetInternet()){
    if(rtcAvailable){
      Serial.println("No internet — keeping DS3231 time unchanged");
      displayMessage("No Internet","Using RTC time",false);
      delay(1200);
    } else {
      Serial.println("No internet — no DS3231, software clock unavailable");
    }
    return;
  }
  Serial.println("Internet OK — syncing NTP...");
  timeClient.begin();
  bool ntpOk=false;
  for(int i=0;i<5&&!ntpOk;i++){ ntpOk=timeClient.update(); if(!ntpOk){timeClient.forceUpdate();delay(400);} }
  if(!ntpOk||!timeClient.isTimeSet()){ Serial.println("NTP update failed"); return; }
  unsigned long epoch = timeClient.getEpochTime();
  if(epoch < 1704067200UL){ Serial.println("NTP implausible — ignoring"); return; }
  if(rtcAvailable){
    rtc.adjust(DateTime((uint32_t)epoch));
    clearRTCOSF();
    long diff = (long)rtc.now().unixtime() - (long)epoch;
    if(rtc.lostPower() || diff < -5 || diff > 5){
      rtcTrusted=false; rtcSynced=false;
      Serial.println("DS3231 write FAILED - check wiring/module");
      return;
    }
    rtcTrusted=true; rtcSynced=true;
    lastGoodLocal=epoch;
    saveRTCTimestamp(epoch);
    lastFloorSave=millis();
    Serial.println("DS3231 updated from NTP: " + getCurrentDateStr() + " " + getCurrentTimeStr());
  } else {
    // FIX #13: no DS3231 — act as one using WiFi/NTP-derived software time.
    setSoftClock((uint32_t)epoch);
    rtcSynced = true;
    Serial.println("No DS3231 — software clock synced from NTP: " + getCurrentDateStr() + " " + getCurrentTimeStr());
  }
}

// ============================================================
// SD CARD INIT
// ============================================================
void loadApPassword() {
  File f = SD.open(FILE_AP_CFG, FILE_READ);
  if (f) { apPassword = f.readStringUntil('\n'); apPassword.trim(); f.close(); }
  if (apPassword.length() >= 8) return;
  const char* chars = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";
  apPassword = "";
  for (int i = 0; i < 10; i++) apPassword += chars[esp_random() % 31];
  SD.remove(FILE_AP_CFG);
  File w = SD.open(FILE_AP_CFG, FILE_WRITE);
  if (w) { w.println(apPassword); w.close(); }
}

void initFS() {
  sdReady = true;
  uint8_t  cardType   = SD.cardType();
  uint64_t cardSizeMB = SD.cardSize() / (1024ULL*1024ULL);
  String typeStr = "UNKNOWN";
  if     (cardType==CARD_MMC)  typeStr="MMC";
  else if(cardType==CARD_SD)   typeStr="SDSC";
  else if(cardType==CARD_SDHC) typeStr="SDHC";
  Serial.printf("SD ready. Type=%s  Size=%lluMB  Heap=%u\n",
                typeStr.c_str(), cardSizeMB, ESP.getFreeHeap());
  if(SD.exists(FILE_WL_TMP))   SD.remove(FILE_WL_TMP);
  if(SD.exists(FILE_SORT_TMP)) SD.remove(FILE_SORT_TMP);
  if(SD.exists(FILE_QUEUE_TMP)&&!SD.exists(FILE_QUEUE)) SD.rename(FILE_QUEUE_TMP, FILE_QUEUE);  // power lost mid-trim
  if(SD.exists(FILE_QUEUE_TMP)&& SD.exists(FILE_QUEUE)) SD.remove(FILE_QUEUE_TMP);
}

// ============================================================
// WHITELIST HELPERS
// ============================================================
void safeStrCpy(char* dst, const char* src, size_t n) {
  memset(dst,0,n); strncpy(dst,src,n-1);
}

int getWhitelistCount() {
  if(!SD.exists(FILE_WHITELIST)) return 0;
  File f = SD.open(FILE_WHITELIST,FILE_READ);
  int cnt = f ? (f.size()/RECORD_SIZE) : 0;
  if(f) f.close();
  return cnt;
}

bool readRecord(File& f, int idx, StudentRec& rec) {
  if(!f.seek((uint32_t)idx*RECORD_SIZE)) return false;
  return f.read((uint8_t*)&rec,RECORD_SIZE)==RECORD_SIZE;
}

int findStudentByUID(const String& uid) {
  if(!SD.exists(FILE_WHITELIST)) return -1;
  File f = SD.open(FILE_WHITELIST,FILE_READ);
  if(!f) return -1;
  int total = f.size()/RECORD_SIZE;
  if(total==0){ f.close(); return -1; }
  String uidU = uid; uidU.toUpperCase();
  int lo=0, hi=total-1, found=-1;
  StudentRec rec;
  while(lo<=hi){
    int mid=lo+(hi-lo)/2;
    if(!readRecord(f,mid,rec)) break;
    String ru=String(rec.cardUID); ru.toUpperCase();
    int cmp=uidU.compareTo(ru);
    if(cmp==0){found=mid;break;}
    else if(cmp<0) hi=mid-1;
    else lo=mid+1;
  }
  f.close(); return found;
}

int findStudentLinear(const String& uid) {
  File f = SD.open(FILE_WHITELIST,FILE_READ);
  if(!f) return -1;
  String uidU=uid; uidU.toUpperCase();
  StudentRec rec; int idx=0;
  while(f.read((uint8_t*)&rec,RECORD_SIZE)==RECORD_SIZE){
    String ru=String(rec.cardUID); ru.toUpperCase();
    if(ru==uidU){ f.close(); return idx; }
    idx++; yield();
  }
  f.close(); return -1;
}

bool getStudentRecord(int idx, StudentRec& rec) {
  File f = SD.open(FILE_WHITELIST,FILE_READ);
  if(!f){ DLOG("getStudentRecord: open failed"); return false; }
  bool ok = readRecord(f,idx,rec);
  f.close();
  DLOGF("getStudentRecord: idx=%d uid=%s status=%d ts=%u",idx,rec.cardUID,rec.lastStatus,rec.lastTs);
  return ok;
}

// FIX #6: removed redundant first SD open — uses studentCount global for bounds check
bool updateStudentStatus(int idx, uint8_t newStatus, uint32_t ts) {
  DLOGF("updateStudentStatus (in-place): idx=%d status=%d ts=%u", idx, newStatus, ts);
  // Use global studentCount instead of opening the file just to read its size
  if(idx < 0 || idx >= studentCount) {
    Serial.println("WARN: updateStudentStatus idx out of range");
    return false;
  }
  File f = SD.open(FILE_WHITELIST, "r+");
  if(!f){ Serial.println("WARN: cannot open whitelist r+"); return false; }
  bool ok = true;
  uint32_t offStatus = (uint32_t)idx * RECORD_SIZE + offsetof(StudentRec, lastStatus);
  uint32_t offTs     = (uint32_t)idx * RECORD_SIZE + offsetof(StudentRec, lastTs);
  if(!f.seek(offStatus))               ok = false;
  else if(f.write(&newStatus, 1) != 1) ok = false;
  if(ok && !f.seek(offTs))             ok = false;
  else if(ok && f.write((const uint8_t*)&ts, 4) != 4) ok = false;
  f.flush(); f.close();
  if(!ok){ Serial.println("!!!! IN-PLACE WRITE FAILED !!!!"); return false; }
  DLOG("in-place write OK"); return true;
}

// ============================================================
// SORT
// ============================================================
int cmpStudentRec(const void* a, const void* b) {
  return strcmp(((StudentRec*)a)->cardUID,((StudentRec*)b)->cardUID);
}

bool sortWhitelistFile(int count) {
  StudentRec* buf=(StudentRec*)malloc((size_t)count*RECORD_SIZE);
  if(buf){
    File fr=SD.open(FILE_WHITELIST,FILE_READ);
    if(!fr){ free(buf); return false; }
    int n=0;
    for(int i=0;i<count;i++){
      if(fr.read((uint8_t*)&buf[i],RECORD_SIZE)!=RECORD_SIZE) break; n++;
    }
    fr.close();
    qsort(buf,n,RECORD_SIZE,cmpStudentRec);
    if(SD.exists(FILE_SORT_TMP)) SD.remove(FILE_SORT_TMP);
    File fw=SD.open(FILE_SORT_TMP,FILE_WRITE);
    if(!fw){ free(buf); return false; }
    bool writeOk=true;
    for(int i=0;i<n;i++){
      if(fw.write((uint8_t*)&buf[i],RECORD_SIZE)!=RECORD_SIZE){ writeOk=false; break; }
    }
    fw.close(); free(buf);
    if(!writeOk || !SD.exists(FILE_SORT_TMP)){ SD.remove(FILE_SORT_TMP); return false; }
    SD.remove(FILE_WHITELIST);
    SD.rename(FILE_SORT_TMP,FILE_WHITELIST);
    return true;
  }
  return fileBasedBubbleSort(count);
}

bool fileBasedBubbleSort(int count) { return sortWhitelistInRAM(count); }

bool sortWhitelistInRAM(int count) {
  int needed=count*RECORD_SIZE;
  if((int)ESP.getFreeHeap()<needed+4096) return false;
  StudentRec* arr=(StudentRec*)malloc(needed);
  if(!arr) return false;
  File fr=SD.open(FILE_WHITELIST,FILE_READ);
  if(!fr){ free(arr); return false; }
  int n=0;
  for(int i=0;i<count;i++){
    if(fr.read((uint8_t*)&arr[i],RECORD_SIZE)!=RECORD_SIZE) break; n++;
  }
  fr.close();
  qsort(arr,n,RECORD_SIZE,cmpStudentRec);
  File fw=SD.open(FILE_WHITELIST,FILE_WRITE);
  if(!fw){ free(arr); return false; }
  for(int i=0;i<n;i++) fw.write((uint8_t*)&arr[i],RECORD_SIZE);
  fw.close(); free(arr); return true;
}

// ============================================================
// BACKUP TABLE  (FIX #7 — sorted for binary search)
// ============================================================
struct BackupEntry {
  char     uid[10];
  uint8_t  lastStatus;
  uint32_t lastTs;
};

static BackupEntry* bakTable    = nullptr;
static int          bakTableLen = 0;

static int cmpBackupEntry(const void* a, const void* b) {
  return strcmp(((BackupEntry*)a)->uid, ((BackupEntry*)b)->uid);
}

static void buildBackupTable() {
  bakTable    = nullptr;
  bakTableLen = 0;
  if(!SD.exists(FILE_WL_BAK)) return;
  File bak = SD.open(FILE_WL_BAK, FILE_READ);
  if(!bak) return;
  int n = bak.size() / RECORD_SIZE;
  if(n <= 0){ bak.close(); return; }
  bakTable = (BackupEntry*)malloc((size_t)n * sizeof(BackupEntry));
  if(!bakTable){ bak.close(); return; }
  StudentRec tmp;
  for(int i=0; i<n; i++){
    if(bak.read((uint8_t*)&tmp, RECORD_SIZE) != RECORD_SIZE) break;
    String ru = String(tmp.cardUID); ru.toUpperCase();
    safeStrCpy(bakTable[bakTableLen].uid, ru.c_str(), 10);
    bakTable[bakTableLen].lastStatus = tmp.lastStatus;
    bakTable[bakTableLen].lastTs     = tmp.lastTs;
    bakTableLen++;
    yield();
  }
  bak.close();
  // FIX #7: sort so lookupBackupStatus can binary-search
  qsort(bakTable, bakTableLen, sizeof(BackupEntry), cmpBackupEntry);
  Serial.println("Backup table built+sorted: " + String(bakTableLen) + " entries, heap=" + String(ESP.getFreeHeap()));
}

// FIX #7: binary search instead of linear scan → O(log n)
static bool lookupBackupStatus(const String& uid, uint8_t& outStatus, uint32_t& outTs) {
  if(bakTable && bakTableLen > 0){
    int lo=0, hi=bakTableLen-1;
    const char* key = uid.c_str();
    while(lo<=hi){
      int mid=lo+(hi-lo)/2;
      int cmp=strcmp(key, bakTable[mid].uid);
      if(cmp==0){ outStatus=bakTable[mid].lastStatus; outTs=bakTable[mid].lastTs; return true; }
      else if(cmp<0) hi=mid-1;
      else lo=mid+1;
    }
    return false;
  }
  // fallback: slow SD scan (only if malloc failed during buildBackupTable)
  if(!SD.exists(FILE_WL_BAK)) return false;
  File bak = SD.open(FILE_WL_BAK, FILE_READ);
  if(!bak) return false;
  StudentRec tmp; bool found = false;
  while(bak.read((uint8_t*)&tmp, RECORD_SIZE) == RECORD_SIZE){
    String ru = String(tmp.cardUID); ru.toUpperCase();
    if(ru == uid){ outStatus=tmp.lastStatus; outTs=tmp.lastTs; found=true; break; }
    yield();
  }
  bak.close();
  return found;
}

// ============================================================
// FETCH WHITELIST  (FIX #1 #2 #3 #4 #5)
// ============================================================
//
// FIX #1: Chunk stripping removed from the default path.
//   After HTTPC_FORCE_FOLLOW_REDIRECTS the ESP32 HTTPClient's
//   getStreamPtr() exposes already-decoded bytes — the chunked
//   framing was already consumed internally.  Stripping it again
//   ate real JSON bytes.  We now read the stream directly.
//   If for some reason raw chunked bytes appear (detectable by
//   Transfer-Encoding header), we apply a lightweight skipper
//   only then.
//
// FIX #5: Live internet check before attempting the 60 s HTTP
//   call.  Bails within ~8 s if the connected WiFi has no route.

static bool splitUrl(const String& url, bool& https, String& host, int& port, String& path);

// Reads one header/size line with its own timeout
bool netLine(WiFiClientSecure& c, String& line, unsigned long timeout) {
  line = ""; unsigned long t = millis();
  while (millis() - t < timeout) {
    if (c.available()) {
      char ch = c.read();
      if (ch == '\n') { line.trim(); return true; }
      line += ch;
    } else if (!c.connected()) return false;
    else delay(2);
  }
  return false;
}

// Copy n body bytes (n < 0: until the server closes) into the file
bool netCopy(WiFiClientSecure& c, File& f, long n) {
  uint8_t buf[512];
  unsigned long t = millis();
  long total = 0;
  while (n != 0) {
    int avail = c.available();
    if (avail > 0) {
      int want = min(avail, (int)sizeof(buf));
      if (n > 0) want = min((long)want, n);
      int got = c.read(buf, want);
      if (got > 0) {
        size_t w = f.write(buf, got);
        if (w != (size_t)got) {
          Serial.printf("[SD] f.write failed: wrote %u/%d at offset %ld\n", (unsigned)w, got, total);
          return false;
        }
        total += got;
        if (n > 0) n -= got;
        t = millis();
      }
    } else if (!c.connected()) {
      if (n > 0) {
        Serial.printf("[NET] closed early: got %ld, remaining %ld\n", total, n);
      }
      return n < 0;
    } else if (millis() - t > 20000UL) {
      Serial.printf("[NET] timeout: got %ld, remaining %ld\n", total, n);
      return false;
    } else {
      delay(2);
    }
    yield();
  }
  return true;
}

// GET with redirects and chunked decoding, saved to SD.
// Returns HTTP code; -1 connect, -2 timeout, -3 incomplete/SD error
void logTlsError(WiFiClientSecure& c, const String& host) {
  char err[128] = {0};
  int n = c.lastError(err, sizeof(err));
  Serial.printf("[TLS] connect to '%s' failed: %d %s | free heap %u, largest block %u\n",
                host.c_str(), n, err, ESP.getFreeHeap(), ESP.getMaxAllocHeap());
}

int httpsGetToFile(String url, const char* path, const String& key) {
  String keyHost;   // only send the key to the host we were configured with
  for (int hop = 0; hop < 5; hop++) {
    bool https; String host, p; int port;
    if (!splitUrl(url, https, host, port, p)) return -1;

    WiFiClientSecure c;
    c.setCACert(ROOT_CAS);
    if (!c.connect(host.c_str(), port)) {
      logTlsError(c, host);
      return -1;
    }

    if (hop == 0) keyHost = host;
    c.print("GET " + p + " HTTP/1.1\r\nHost: " + host + "\r\n");
    if (key.length() && host == keyHost) c.print("X-Device-Key: " + key + "\r\n");
    c.print("Connection: close\r\n\r\n");

    String line;
    if (!netLine(c, line, 60000UL)) return -2;
    int code = line.substring(9, 12).toInt();

    String location; bool chunked = false; long length = -1;
    while (netLine(c, line, 20000UL) && line.length()) {
      String low = line; low.toLowerCase();
      if (low.startsWith("location:")) {
        location = line.substring(9);
        location.trim();
      } else if (low.startsWith("content-length:")) {
        length = low.substring(15).toInt();
      } else if (low.startsWith("transfer-encoding:") && low.indexOf("chunked") > 0) {
        chunked = true;
      }
    }

    if (code >= 300 && code < 400 && location.length()) {
      if (location.startsWith("/")) location = "https://" + host + location;
      url = location;
      continue;
    }
    if (code != 200) return code;

    if (SD.exists(path) && !SD.remove(path)) {
      Serial.printf("[SD] remove failed for %s\n", path);
    }
    File f = SD.open(path, FILE_WRITE);
    if (!f) {
      Serial.printf("[SD] open FILE_WRITE failed for %s (free heap %u)\n", path, ESP.getFreeHeap());
      return -3;
    }

    bool ok = false;
    if (!chunked) {
      ok = netCopy(c, f, length);
    } else {
      ok = true;
      while (netLine(c, line, 20000UL)) {
        int semi = line.indexOf(';');
        if (semi >= 0) line = line.substring(0, semi);
        long n = strtol(line.c_str(), nullptr, 16);
        if (n == 0) break;
        if (!netCopy(c, f, n)) { ok = false; break; }
        String crlf;
        netLine(c, crlf, 5000UL); // consume trailing CRLF after chunk if present
      }
    }

    f.flush();
    f.close();
    if (!ok) {
      Serial.printf("[SD/NET] body copy incomplete for %s (chunked=%d, len=%ld)\n", path, chunked, length);
      SD.remove(path);
      return -3;
    }
    return 200;
  }
  return -1;
}

String urlEncode(const String& in) {
  String out; char hex[4];
  for (size_t i = 0; i < in.length(); i++) {
    char c = in[i];
    if (isalnum((unsigned char)c) || c=='-' || c=='_' || c=='.') out += c;
    else { snprintf(hex, sizeof(hex), "%%%02X", (uint8_t)c); out += hex; }
  }
  return out;
}

bool fetchWhitelistFromServer() {
  if (WiFi.status() != WL_CONNECTED) return false;

  // FIX #5: verify internet live rather than trusting stale flag
  if (!checkAndSetInternet()) {
    Serial.println("fetchWhitelistFromServer: no internet (live check)");
    displayMessage("No Internet", "Can't fetch now", false);
    delay(1000);
    return false;
  }

  // Send pending records first, then fetch either way
  if (queueCount > 0 && !uploadPaused) uploadQueueToServer();

  Serial.println("\n=== FETCH WHITELIST (streaming) ===");
  displayMessage("Updating", "Connecting...", false);

  // Apps Script can't read headers, so only it gets the key in the URL
  bool gas = scriptUrl.indexOf("script.google.com") >= 0;
  String url = scriptUrl + "?action=getStudentWhitelist";
  if (gas) url += "&apiKey=" + urlEncode(deviceApiKey);
  int code = httpsGetToFile(url, FILE_WL_TMP, gas ? String("") : deviceApiKey);
  if (code != 200) {
    Serial.printf("fetchWhitelist: download failed, code %d\n", code);
    displayMessage("Fetch Error", "Code: " + String(code), false);
    SD.remove(FILE_WL_TMP);
    delay(1500);
    return false;
  }

  // ── Open downloaded temp file before touching FILE_WHITELIST ──────────────
  File body = SD.open(FILE_WL_TMP, FILE_READ);
  if (!body) {
    Serial.println("fetchWhitelist: SD.open(FILE_WL_TMP, READ) failed");
    displayMessage("Fetch Error", "Temp read fail", false);
    SD.remove(FILE_WL_TMP);
    return false;
  }

  // ── Prepare backup and new file ──────────────────────────────────────────
  bool hadExisting = SD.exists(FILE_WHITELIST);
  bool movedToBak = false;
  if (hadExisting) {
    if (SD.exists(FILE_WL_BAK) && !SD.remove(FILE_WL_BAK)) {
      Serial.println("[SD] WARN: could not remove old " FILE_WL_BAK);
    }
    movedToBak = SD.rename(FILE_WHITELIST, FILE_WL_BAK);
    if (!movedToBak) {
      Serial.println("[SD] WARN: rename " FILE_WHITELIST " -> " FILE_WL_BAK " failed");
    } else {
      buildBackupTable();
    }
  }

  if (SD.exists(FILE_WHITELIST) && !SD.remove(FILE_WHITELIST)) {
    Serial.println("[SD] WARN: remove " FILE_WHITELIST " failed");
  }

  File wlFile = SD.open(FILE_WHITELIST, FILE_WRITE);
  if (!wlFile) {
    delay(50);
    wlFile = SD.open(FILE_WHITELIST, FILE_WRITE);
  }
  if (!wlFile) {
    Serial.printf("fetchWhitelist: SD.open(FILE_WHITELIST, WRITE) failed (heap=%u)\n", ESP.getFreeHeap());
    if (bakTable) { free(bakTable); bakTable = nullptr; bakTableLen = 0; }
    if (movedToBak && !SD.exists(FILE_WHITELIST)) {
      SD.rename(FILE_WL_BAK, FILE_WHITELIST);
    }
    body.close();
    displayMessage("SD Error", "Write failed", false);
    return false;
  }

  // ── Stream-parse the JSON body ───────────────────────────────────────────
  const char* needle = "\"students\"";
  int needleLen = strlen(needle);
  int needlePos = 0;
  bool foundArray = false;
  unsigned long streamStart = millis();

  auto readByte = [&](char& out) -> bool {
    int b = body.read();
    if (b < 0) return false;
    out = (char)b;
    return true;
  };

  // Fast-forward to "students"
  while (millis() - streamStart < 45000UL) {
    char c;
    if (!readByte(c)) break;
    if (c == needle[needlePos]) {
      needlePos++;
      if (needlePos == needleLen) { foundArray = true; break; }
    } else {
      needlePos = (c == needle[0]) ? 1 : 0;
    }
    yield();
  }
  if (foundArray) {
    // skip ':' whitespace and '['
    unsigned long t0 = millis();
    while (millis() - t0 < 5000) {
      char c;
      if (!readByte(c)) { foundArray = false; break; }
      if (c == '[') break;
      if (c != ':' && c != ' ' && c != '\r' && c != '\n' && c != '\t') {
        foundArray = false;
        break;
      }
      yield();
    }
  }
  if (!foundArray) {
    Serial.println("fetchWhitelist: '\"students\"' key not found before timeout — stream may be malformed/mis-dechunked");
    wlFile.close();
    SD.remove(FILE_WHITELIST);
    if (bakTable) { free(bakTable); bakTable = nullptr; bakTableLen = 0; }
    if (movedToBak && !SD.exists(FILE_WHITELIST)) SD.rename(FILE_WL_BAK, FILE_WHITELIST);
    body.close();
    SD.remove(FILE_WL_TMP);
    displayMessage("Server Error", "Bad response", false);
    return false;
  }

  // ── Read objects one at a time ───────────────────────────────────────────
  const int OBJ_BUF = 640;
  uint8_t* objBuf = (uint8_t*)malloc(OBJ_BUF);
  if (!objBuf) {
    wlFile.close();
    SD.remove(FILE_WHITELIST);
    if (bakTable) { free(bakTable); bakTable = nullptr; bakTableLen = 0; }
    if (movedToBak && !SD.exists(FILE_WHITELIST)) SD.rename(FILE_WL_BAK, FILE_WHITELIST);
    body.close();
    SD.remove(FILE_WL_TMP);
    displayMessage("Error", "Out of memory", false);
    return false;
  }

  StaticJsonDocument<640> stuDoc;
  int parsed = 0;
  bool inObject = false;
  bool complete = false;   // saw the closing ]
  bool inStr = false;
  bool escNext = false;
  int depth = 0;
  int objPos = 0;
  unsigned long tStream = millis();

  displayMessage("Updating", "Downloading...", false);

  while (millis() - tStream < 90000UL) {
    char c;
    if (!readByte(c)) break;

    if (!inObject) {
      if (c == '{') {
        inObject = true; depth = 1; objPos = 0; inStr = false; escNext = false;
        objBuf[objPos++] = (uint8_t)c;
      } else if (c == ']') {
        complete = true;
        break;
      }
      continue;
    }

    if (objPos < OBJ_BUF - 1) objBuf[objPos++] = (uint8_t)c;

    // track string context so braces inside values don't skew depth
    if (escNext) {
      escNext = false;
    } else if (inStr) {
      if (c == '\\') escNext = true;
      else if (c == '"') inStr = false;
    } else {
      if (c == '"') inStr = true;
      else if (c == '{') depth++;
      else if (c == '}') {
        depth--;
        if (depth == 0) {
          inObject = false; inStr = false; escNext = false;
          DeserializationError derr = deserializeJson(stuDoc, objBuf, objPos);
          if (derr == DeserializationError::Ok) {
            StudentRec rec; memset(&rec, 0, sizeof(rec));
            String uid = stuDoc["cardUID"].as<String>(); uid.toUpperCase(); uid.trim();
            safeStrCpy(rec.cardUID,   uid.c_str(),              10);
            safeStrCpy(rec.studentId, stuDoc["studentId"] | "", 32);
            safeStrCpy(rec.name,      stuDoc["name"]      | "", 64);
            safeStrCpy(rec.cls,       stuDoc["class"]     | "", 32);
            if (movedToBak) {
              uint8_t oldSt = 0; uint32_t oldTs = 0;
              if (lookupBackupStatus(uid, oldSt, oldTs)) {
                rec.lastStatus = oldSt;
                rec.lastTs     = oldTs;
              }
            }
            wlFile.write((uint8_t*)&rec, RECORD_SIZE);
            parsed++;
            if (parsed % 100 == 0) {
              displayMessage("Updating", "Received " + String(parsed), false);
              yield();
            }
          } else {
            Serial.printf("WARN: JSON parse fail record ~%d: %s len=%d content: %.*s\n",
                          parsed, derr.c_str(), objPos, min(objPos, 80), (char*)objBuf);
          }
          objPos = 0;
        }
      }
    }
    yield();
  }

  Serial.printf("Stream done: parsed=%d elapsed=%lums heap=%u\n", parsed, millis() - tStream, ESP.getFreeHeap());
  free(objBuf);
  if (bakTable) { free(bakTable); bakTable = nullptr; bakTableLen = 0; }
  wlFile.flush();
  wlFile.close();
  body.close();

  SD.remove(FILE_WL_TMP);
  if (parsed == 0 || !complete) {
    SD.remove(FILE_WHITELIST);
    if (movedToBak && !SD.exists(FILE_WHITELIST)) SD.rename(FILE_WL_BAK, FILE_WHITELIST);
    displayMessage("Fetch Error", parsed ? "List incomplete" : "0 students", false);
    Serial.println("fetchWhitelist: 0 parsed — original list restored");
    // FIX #4: keep studentCount as-is from SD; don't zero it
    return false;
  }
  if (movedToBak) SD.remove(FILE_WL_BAK);

  // FIX #4: only update studentCount after confirmed successful parse
  displayMessage("Sorting", String(parsed) + " records...", false);
  sortWhitelistFile(parsed);
  studentCount = parsed;   // authoritative update after sort
  Serial.println("=== WHITELIST READY: " + String(parsed) + " ===");
  displayMessage("Done!", String(parsed) + " students", false);
  sndWhitelistRefreshed(); ledUploadOK(); delay(800);
  return true;
}

// ============================================================
// QUEUE
// ============================================================
void initQueue() {
  if(!SD.exists(FILE_QUEUE)){ queueCount=0; uploadPending=false; return; }
  File f=SD.open(FILE_QUEUE,FILE_READ);
  queueCount= f ? (f.size()/QUEUE_REC_SIZE) : 0;
  if(f) f.close();
  uploadPending=(queueCount>0);
  Serial.println("Queue on boot: "+String(queueCount));
}

bool addToQueue(uint32_t ts, const String& cardUID, const String& studentId,
                const String& name, const String& cls, uint8_t status) {
  if(queueCount>=MAX_QUEUE_RECS) return false;
  QueueRec rec; memset(&rec,0,sizeof(rec));
  rec.timestamp=ts;
  safeStrCpy(rec.cardUID,  cardUID.c_str(),  10);
  safeStrCpy(rec.studentId,studentId.c_str(),32);
  safeStrCpy(rec.name,     name.c_str(),     64);
  safeStrCpy(rec.cls,      cls.c_str(),      32);
  rec.status=status;
  File f=SD.open(FILE_QUEUE,FILE_APPEND);
  if(!f){ Serial.println("ERROR: cannot append to queue!"); return false; }
  f.write((uint8_t*)&rec,QUEUE_REC_SIZE);
  f.flush(); f.close();
  queueCount++; uploadPending=true;
  Serial.println("Queued ["+String(queueCount)+"] "+name+" -> "+(status?"IN":"OUT"));
  return true;
}

void clearQueue() {
  SD.remove(FILE_QUEUE);
  queueCount=0; uploadPending=false;
  Serial.println("Queue cleared");
} 

void trimQueueFront(int n) {
  File fr = SD.open(FILE_QUEUE, FILE_READ);
  File fw = SD.open(FILE_QUEUE_TMP, FILE_WRITE);
  if (!fr || !fw) { if(fr) fr.close(); if(fw) fw.close(); return; }
  static uint8_t buf[QUEUE_REC_SIZE * 14];
  fr.seek((uint32_t)n * QUEUE_REC_SIZE);
  int kept = 0; size_t got;
  while ((got = fr.read(buf, sizeof(buf))) >= QUEUE_REC_SIZE) {
    size_t whole = got - (got % QUEUE_REC_SIZE);
    if (fw.write(buf, whole) != whole) { fr.close(); fw.close(); return; }  // keep the old queue
    kept += whole / QUEUE_REC_SIZE;
    yield();
  }
  fr.close(); fw.close();
  SD.remove(FILE_QUEUE);
  SD.rename(FILE_QUEUE_TMP, FILE_QUEUE);
  queueCount = kept; uploadPending = (kept > 0);
  Serial.println("trimQueueFront: removed "+String(n)+", kept "+String(kept));
}

static String safeField(const char* src, size_t maxLen) {
  String out; out.reserve(maxLen);
  for(size_t i=0;i<maxLen&&src[i]!='\0';i++){
    char c=src[i]; if(c>=0x20&&c<0x7F) out+=c;
  }
  return out;
}

void pollScanDuringNetwork() {
  if (!mfrc522.PICC_IsNewCardPresent()) return;
  if (!mfrc522.PICC_ReadCardSerial())   return;
  String cardUID = "";
  for (byte i = 0; i < mfrc522.uid.size; i++) {
    if (mfrc522.uid.uidByte[i] < 0x10) cardUID += "0";
    cardUID += String(mfrc522.uid.uidByte[i], HEX);
  }
  cardUID.toUpperCase();
  mfrc522.PICC_HaltA(); mfrc522.PCD_StopCrypto1();
  processAttendanceFast(cardUID);   // touches FILE_WHITELIST/FILE_QUEUE — separate from the upload's in-memory body, safe mid-flight
}

// ============================================================
// HTTP POST WITH REDIRECT + TIMEOUT
// ============================================================
static bool splitUrl(const String& url, bool& https, String& host, int& port, String& path) {
  int p = url.indexOf("://");
  if (p < 0) return false;
  https = url.startsWith("https://");
  String rest = url.substring(p + 3);
  rest.trim();

  int slash = rest.indexOf('/');
  int query = rest.indexOf('?');
  int splitIdx = -1;
  if (slash >= 0 && query >= 0) splitIdx = min(slash, query);
  else if (slash >= 0) splitIdx = slash;
  else if (query >= 0) splitIdx = query;

  String hostport = (splitIdx < 0) ? rest : rest.substring(0, splitIdx);
  if (slash >= 0 && (query < 0 || slash < query)) {
    path = rest.substring(slash);
  } else if (query >= 0) {
    path = "/" + rest.substring(query);
  } else {
    path = "/";
  }

  int colon = hostport.indexOf(':');
  if (colon >= 0) {
    host = hostport.substring(0, colon);
    port = hostport.substring(colon + 1).toInt();
  } else {
    host = hostport;
    port = https ? 443 : 80;
  }
  host.trim();
  return host.length() > 0;
}

static int httpsPostWithRedirect(const String& url, const String& body,
                                  String& responseOut, int maxRedirects=3) {
  String currentUrl = url;
  bool useGet = false;
  unsigned long startMs = millis();

  for (int hop = 0; hop <= maxRedirects; hop++) {
    if (millis() - startMs > UPLOAD_TIMEOUT_MS) { Serial.println("[HTTP] Upload timeout exceeded"); return -2; }

    bool https; String host, path; int port;
    if (!splitUrl(currentUrl, https, host, port, path)) return -1;

    WiFiClientSecure client;
    client.setCACert(ROOT_CAS);
    if (!client.connect(host.c_str(), port)) { logTlsError(client, host); return -1; }

    client.print(String(useGet ? "GET " : "POST ") + path + " HTTP/1.1\r\n");
    client.print("Host: " + host + "\r\n");
    client.print("Connection: close\r\n");
    if (!useGet) {
      client.print("Content-Type: application/json\r\n");
      client.print("Content-Length: " + String(body.length()) + "\r\n\r\n");
      const size_t CH = 512; size_t sent = 0;
      while (sent < body.length()) {
        size_t n = min(CH, body.length() - sent);
        client.write((const uint8_t*)body.c_str() + sent, n);
        sent += n;
        pollScanDuringNetwork();     // <-- scanning happens between chunks
        yield();
      }
    } else {
      client.print("\r\n");
    }

    unsigned long waitStart = millis();
    while (!client.available()) {
      if (!client.connected()) { Serial.println("[HTTP] closed early"); client.stop(); return -1; }
      if (millis() - waitStart > 25000UL) { Serial.println("[HTTP] response timeout"); client.stop(); return -2; }
      pollScanDuringNetwork();       // <-- scanning happens while waiting for Apps Script to finish
      delay(5); yield();
    }

    String statusLine = client.readStringUntil('\n');
    int code = statusLine.substring(9, 12).toInt();

    String location; bool rawChunked = false;
    while (client.connected()) {
      String line = client.readStringUntil('\n');
      if (line == "\r" || line.length() == 0) break;
      if (line.startsWith("Location:")) { location = line.substring(9); location.trim(); }
      if (line.startsWith("Transfer-Encoding:") && line.indexOf("chunked") >= 0) rawChunked = true;
      pollScanDuringNetwork();
    }

    // read body, stripping chunk framing if present — same technique as fetchWhitelistFromServer()
    String resp; resp.reserve(512);
    enum { CS_DATA, CS_SIZE, CS_SIZE_LF } cs = rawChunked ? CS_SIZE : CS_DATA;
    while (client.available() || client.connected()) {
      while (client.available()) {
        char c = (char)client.read();
        if (!rawChunked) { resp += c; continue; }
        if (cs == CS_DATA) { if (c=='\r'){cs=CS_SIZE_LF;} else resp += c; }
        else if (cs == CS_SIZE_LF) { cs = (c=='\n') ? CS_SIZE : CS_DATA; if(cs==CS_DATA) resp += c; }
        else if (cs == CS_SIZE) { if (c=='\n') cs = CS_DATA; }
      }
      if (!client.connected()) break;
      pollScanDuringNetwork();
      delay(2); yield();
    }
    client.stop();

    Serial.printf("[HTTP hop %d] %s %d  elapsed=%lums\n", hop, useGet?"GET":"POST", code, millis()-startMs);

    if (code==301||code==302||code==303||code==307||code==308) {
      if (!location.length()) return code;
      if (location.startsWith("/")) location = (https?"https://":"http://") + host + location;
      currentUrl = location; useGet = true; continue;
    }
    responseOut = resp;
    return code;
  }
  return -1;
}

// ============================================================
// UPLOAD QUEUE
// ============================================================
bool uploadQueueToServer() {
  if(isUploading){
    if(millis() - uploadingStartMs > 90000UL){
      Serial.println("Upload flag stuck — force clearing");
      isUploading = false;
    } else {
      Serial.println("Upload already in progress");
      return false;
    }
  }
  if(WiFi.status()!=WL_CONNECTED) return false;
  // FIX #10: don't gate on the cached hasInternet flag — it can be a stale
  // or environment-specific false negative (e.g. connectivity-check domain
  // filtered while the real API endpoint is reachable). Just attempt the
  // POST; the existing code<=0 handling below already preserves the queue
  // on genuine network failure.
  if(queueCount==0){ uploadPending=false; return true; }
  if(uploadPaused){ Serial.println("Upload paused — skipping"); return false; }
  isUploading = true;
  uploadingStartMs = millis();
  Serial.println("=== UPLOAD QUEUE ("+String(queueCount)+") ===");
  lastUploadAttempt=millis();
  File f=SD.open(FILE_QUEUE,FILE_READ);
  if(!f){ isUploading = false; return false; }
  String body;
  body.reserve(64+UPLOAD_BATCH*230);
  body="{\"action\":\"batchMarkAttendance\",\"apiKey\":\"";
  body+=String(deviceApiKey); body+="\",\"deviceId\":\""; body+=String(deviceId); body+="\",\"logs\":[";
  QueueRec rec; bool first=true; int count=0;
  while(count<UPLOAD_BATCH && f.read((uint8_t*)&rec,QUEUE_REC_SIZE)==QUEUE_REC_SIZE){
    if(!first) body+=","; first=false;
    body+="{\"timestamp\":"; body+=rec.timestamp;
    body+=",\"cardUID\":\"";   body+=safeField(rec.cardUID,  sizeof(rec.cardUID));   body+="\"";
    body+=",\"studentId\":\""; body+=safeField(rec.studentId,sizeof(rec.studentId)); body+="\"";
    body+=",\"name\":\"";      body+=safeField(rec.name,     sizeof(rec.name));      body+="\"";
    body+=",\"class\":\"";     body+=safeField(rec.cls,      sizeof(rec.cls));       body+="\"";
    body+=",\"status\":\"";    body+=(rec.status?"IN":"OUT"); body+="\"}";
    count++; yield();
  }
  f.close();
  body+="]}";
  String response;
  int code=httpsPostWithRedirect(String(scriptUrl),body,response);
  Serial.println("Upload code: "+String(code));

  bool result = false;

  if(code == -2){
    displayMessage("Upload Timeout","Will retry later",false);
    sndUploadFail(); ledUploadFail(); delay(1000);
  } else if(code <= 0){
    Serial.println("Upload FAILED (network) — queue preserved");
    sndUploadFail(); ledUploadFail();
  } else if(code >= 400 && code < 500){
    Serial.println("Upload FAILED (client error "+String(code)+") — queue preserved");
    sndUploadFail(); ledUploadFail();
  } else if(code >= 500 || (code >= 300 && code < 400)){
    Serial.println("Upload FAILED (server error "+String(code)+") — queue preserved");
    sndUploadFail(); ledUploadFail();
  } else {
    StaticJsonDocument<512> rDoc;
    StaticJsonDocument<96> filter;
    filter["success"]=true; filter["successCount"]=true; filter["message"]=true;
    if(deserializeJson(rDoc, response, DeserializationOption::Filter(filter)) != DeserializationError::Ok){
      sndUploadFail(); ledUploadFail();
    } else if(!rDoc["success"].as<bool>()){
      Serial.println("Upload REJECTED: " + rDoc["message"].as<String>());
      sndUploadFail(); ledUploadFail();
    } else {
      Serial.println("Upload OK: " + String(rDoc["successCount"]|0) + "/" + String(count));
      trimQueueFront(count); lastBatchUpload = millis(); lastBatchUpload = millis();
      sndUploadOK(); ledUploadOK();
      result = true;
    }
  }

  if(!result){
    lastBatchUpload = millis();
    displayMessage("Upload Failed","Code "+String(code),false);
    scanResultUntil = millis()+3000;
  }
  lastUploadFailed = !result;
  isUploading = false;
  return result;
}

// ============================================================
// ATTENDANCE
// ============================================================
bool processAttendanceFast(const String& cardUID) {
  // FIX #15: refuse the scan rather than record a wrong date/time
  verifyRTC();
  if(!timeAvailable()){
    displayMessage("Clock Not Set","Connect WiFi\nto sync time",false);
    sndError(); ledRed(300);
    lastCardUID="";
    return false;
  }
  Serial.println("\n[SCAN] Card: "+cardUID);
  File f = SD.open(FILE_WHITELIST, FILE_READ);
  if(!f){
    Serial.println("[SCAN] SD open fail (processAttendanceFast)");
    displayMessage("Error","SD open fail",false);
    sndError(); ledUnknownCard(); return false;
  }
  int total = (int)(f.size() / RECORD_SIZE);
  String uidU = cardUID; uidU.toUpperCase();
  int lo=0, hi=total-1, idx=-1;
  StudentRec rec;
  while(lo<=hi){
    int mid=lo+(hi-lo)/2;
    if(!f.seek((uint32_t)mid*RECORD_SIZE)) break;
    if(f.read((uint8_t*)&rec,RECORD_SIZE)!=RECORD_SIZE) break;
    String ru=String(rec.cardUID); ru.toUpperCase();
    int cmp=uidU.compareTo(ru);
    if(cmp==0){ idx=mid; break; }
    else if(cmp<0) hi=mid-1;
    else lo=mid+1;
  }
  if(idx<0 && total>0){
    f.seek(0); int i=0;
    while(f.read((uint8_t*)&rec,RECORD_SIZE)==RECORD_SIZE){
      String ru=String(rec.cardUID); ru.toUpperCase();
      if(ru==uidU){ idx=i; break; }
      i++; yield();
    }
  }
  f.close();
  if(idx<0){
    displayMessage("Unknown Card","Not registered\n"+cardUID,false);
    sndUnknownCard(); ledUnknownCard(); return false;
  }
  uint8_t newStatus=(rec.lastStatus==1)?0:1;
  if(timeAvailable()&&rec.lastTs>0){
    DateTime lastDT((uint32_t)(rec.lastTs+NTP_UTC_OFFSET_SEC));
    DateTime nowDT=getCurrentDateTime();
    if(lastDT.day()!=nowDT.day()||lastDT.month()!=nowDT.month()){
      newStatus=1; DLOG("New day — forcing IN");
    }
  }
  if(queueCount>=MAX_QUEUE_RECS){
    displayMessage("Queue Full","Connect WiFi",false);
    sndError(); ledRed(300); lastCardUID="";
    return false;
  }
  saveTimeFloor();
  uint32_t ts    = getCurrentTimestamp();
  String timeStr = getCurrentTimeStr();
  String name    = String(rec.name);
  String cls     = String(rec.cls);
  String sid     = String(rec.studentId);
  bool queued  = addToQueue(ts,cardUID,sid,name,cls,newStatus);
  if(!queued){
    Serial.println("!!!! QUEUE WRITE FAILED !!!!");
    displayMessage("Not Saved","Tap again",false);
    sndError(); ledRed(300); lastCardUID="";
    return false;
  }
  bool updated = updateStudentStatus(idx,newStatus,ts);
  if(!updated) Serial.println("!!!! STATUS WRITE FAILED !!!!");
  displayAttendanceSuccess(name,cls,newStatus?"IN":"OUT",timeStr);
  if(newStatus==1){ sndCardIn();  ledCardIn();  }
  else             { sndCardOut(); ledCardOut(); }
  return true;
}

// FEATURE: Test mode scan — looks the card up and shows name+section
// (OLED/LCD + Serial) but performs NO writes: no addToQueue(), no
// updateStudentStatus(). Attendance is left completely untouched.
void testModeScan(const String& cardUID) {
  unsigned long lookupStart = millis();
  Serial.println("\n[TEST] Card: "+cardUID);
  File f = SD.open(FILE_WHITELIST, FILE_READ);
  if(!f){
    Serial.println("[TEST] SD open fail");
    displayMessage("Test Mode","SD open fail",false);
    sndError(); ledUnknownCard(); return;
  }
  int total = (int)(f.size() / RECORD_SIZE);
  String uidU = cardUID; uidU.toUpperCase();
  int lo=0, hi=total-1, idx=-1;
  StudentRec rec;
  while(lo<=hi){
    int mid=lo+(hi-lo)/2;
    if(!f.seek((uint32_t)mid*RECORD_SIZE)) break;
    if(f.read((uint8_t*)&rec,RECORD_SIZE)!=RECORD_SIZE) break;
    String ru=String(rec.cardUID); ru.toUpperCase();
    int cmp=uidU.compareTo(ru);
    if(cmp==0){ idx=mid; break; }
    else if(cmp<0) hi=mid-1;
    else lo=mid+1;
  }
  if(idx<0 && total>0){
    f.seek(0); int i=0;
    while(f.read((uint8_t*)&rec,RECORD_SIZE)==RECORD_SIZE){
      String ru=String(rec.cardUID); ru.toUpperCase();
      if(ru==uidU){ idx=i; break; }
      i++; yield();
    }
  }
  f.close();

  if(idx<0){
    Serial.println("[TEST] Unknown card: "+cardUID+"  (lookup "+String(millis()-lookupStart)+"ms)");
    displayMessage("TEST: Unknown","Not registered\n"+cardUID,false);
    sndUnknownCard(); ledUnknownCard();
    return;
  }

  String name = String(rec.name);
  String cls  = String(rec.cls);
  String sid  = String(rec.studentId);
  Serial.println("[TEST] Match: "+sid+"  "+name+"  Section="+cls+
                  "  (lookup "+String(millis()-lookupStart)+"ms)  -- no attendance marked");
  displayTestScan(name, cls);
  sndCardIn(); ledGreen(150);
}

// ============================================================
// DISPLAY HELPERS
// ============================================================
int oledCenterX(const String& text, uint8_t textSize=1) {
  int pxWidth=text.length()*6*textSize;
  int x=(SCREEN_WIDTH-pxWidth)/2;
  return (x<0)?0:x;
}

void displaySplash() {
  display.clearDisplay(); display.setTextSize(1); display.setTextColor(SSD1306_WHITE);
  display.setCursor(oledCenterX("RFID Attendance"),4); display.println("RFID Attendance");
  display.setCursor(oledCenterX("System"),16);          display.println("System");
  display.drawLine(0,26,SCREEN_WIDTH,26,SSD1306_WHITE);
  display.setCursor(oledCenterX("V6.15"),32);             display.println("V6.15");
  display.setCursor(oledCenterX("Initializing..."),46); display.println("Initializing...");
  display.display();
  lcdPrint("RFID Attendance","Initializing...");
}

void displayBoot(const String& title, const String& msg) {
  display.clearDisplay(); display.setTextSize(1); display.setTextColor(SSD1306_WHITE);
  display.setCursor(oledCenterX(title),0); display.println(title);
  display.drawLine(0,10,SCREEN_WIDTH,10,SSD1306_WHITE);
  display.setCursor(oledCenterX(msg),15); display.println(msg);
  display.display();
  lcdPrint(title,msg);
}

void displayIdle() {
  display.clearDisplay(); display.setTextSize(2);
  display.setCursor(oledCenterX("READY",2),0); display.println("READY");
  display.drawLine(0,18,SCREEN_WIDTH,18,SSD1306_WHITE);
  display.setTextSize(1);
  String timeStr = getCurrentTimeStr();
  String dateStr = getCurrentDateStr();
  display.setCursor(oledCenterX(dateStr),20);  display.println(dateStr);
  display.setCursor(oledCenterX(timeStr),30);  display.println(timeStr);
  String tapStr = testMode ? "*** TEST MODE ***" : "Tap your RFID card";
  display.setCursor(oledCenterX(tapStr),41); display.println(tapStr);
  display.drawLine(0,52,SCREEN_WIDTH,52,SSD1306_WHITE);
  String wifiSeg;
  if(uploadPaused){
    wifiSeg="PAUSED";
  } else if(WiFi.status()==WL_CONNECTED){
    int r=WiFi.RSSI();
    wifiSeg=(r>-50)?"W:OK":(r>-65)?"W:Gd":(r>-75)?"W:Fr":"W:Wk";
  } else {
    wifiSeg="W:OFF";
  }
  String statusLine = wifiSeg + " Q:" + String(queueCount) + " S:" + String(studentCount);
  display.setCursor(oledCenterX(statusLine),55); display.print(statusLine);
  display.display();
  lcdPrint(testMode?"** TEST MODE **":dateStr, timeStr+" Q:"+String(queueCount));
}

void displayMessage(const String& title, const String& message, bool) {
  display.clearDisplay(); display.setTextSize(1); display.setTextColor(SSD1306_WHITE);
  display.setCursor(oledCenterX(title),0); display.println(title);
  display.drawLine(0,10,SCREEN_WIDTH,10,SSD1306_WHITE);
  int y=14, start=0;
  for(int i=0;i<=(int)message.length();i++){
    if(i==(int)message.length()||message[i]=='\n'){
      String line=message.substring(start,i);
      display.setCursor(oledCenterX(line),y); display.println(line);
      y+=10; start=i+1; if(y>SCREEN_HEIGHT-8) break;
    }
  }
  display.display();
  String firstLine=message; int nl=firstLine.indexOf('\n');
  if(nl>=0) firstLine=firstLine.substring(0,nl);
  lcdPrint(title,firstLine);
}

void displayCardScanned(const String& uid) {
  display.clearDisplay(); display.setTextSize(1); display.setTextColor(SSD1306_WHITE);
  String title="CARD DETECTED";
  display.setCursor(oledCenterX(title),0); display.println(title);
  display.drawLine(0,10,SCREEN_WIDTH,10,SSD1306_WHITE);
  String uidLine="UID: "+truncate(uid,16);
  display.setCursor(oledCenterX(uidLine),14); display.println(uidLine);
  String lookStr="Looking up...";
  display.setCursor(oledCenterX(lookStr),50); display.println(lookStr);
  display.display();
  lcdPrint("CARD DETECTED",truncate(uid,LCD_COLS));
}

void displayAttendanceSuccess(const String& name, const String& cls,
                               const String& status, const String& timeStr) {
  display.clearDisplay(); display.setTextSize(2);
  display.setCursor(oledCenterX(status,2),0); display.println(status);
  display.drawLine(0,18,SCREEN_WIDTH,18,SSD1306_WHITE);
  display.setTextSize(1);
  String nameT=truncate(name,21);
  String clsT="Class: "+truncate(cls,14);
  String timeT="Time:  "+truncate(timeStr,14);
  display.setCursor(oledCenterX(nameT),22);  display.println(nameT);
  display.setCursor(oledCenterX(clsT),33);   display.println(clsT);
  display.setCursor(oledCenterX(timeT),44);  display.println(timeT);
  String qInfo="Saved";
  if(WiFi.status()!=WL_CONNECTED) qInfo+=" (offline Q:"+String(queueCount)+")";
  else qInfo+=" (Q:"+String(queueCount)+")";
  String qT=truncate(qInfo,21);
  display.setCursor(oledCenterX(qT),55); display.println(qT);
  display.display();
  lcdPrint(status+" "+truncate(name,LCD_COLS-status.length()-1),timeStr);
}

void displayTestScan(const String& name, const String& cls) {
  display.clearDisplay(); display.setTextSize(1); display.setTextColor(SSD1306_WHITE);
  String title="TEST MODE";
  display.setCursor(oledCenterX(title),0); display.println(title);
  display.drawLine(0,10,SCREEN_WIDTH,10,SSD1306_WHITE);
  String nameT=truncate(name,21);
  String clsT="Section: "+truncate(cls,12);
  display.setCursor(oledCenterX(nameT),24); display.println(nameT);
  display.setCursor(oledCenterX(clsT),36);  display.println(clsT);
  String noteStr="No attendance marked";
  display.setCursor(oledCenterX(noteStr),50); display.println(noteStr);
  display.display();
  lcdPrint(truncate(name,LCD_COLS), "Sec:"+truncate(cls,LCD_COLS-4));
}

void displayTestModeToggle(bool on) {
  displayMessage(on?"TEST MODE ON":"TEST MODE OFF",
                 on?"Scanning will NOT\nmark attendance":"Normal scanning\nresumed",false);
  delay(1000);
}

void displayUploading(int count) {
  display.clearDisplay(); display.setTextSize(2);
  String title="Uploading";
  display.setCursor(oledCenterX(title,2),0); display.println(title);
  display.drawLine(0,18,SCREEN_WIDTH,18,SSD1306_WHITE);
  display.setTextSize(1);
  String cntStr="Count: "+String(count);
  String waitStr="Please wait...";
  display.setCursor(oledCenterX(cntStr),36);  display.println(cntStr);
  display.setCursor(oledCenterX(waitStr),48); display.println(waitStr);
  display.display();
  lcdPrint("Uploading...","Count: "+String(count));
}

void displayUploadPaused() {
  display.clearDisplay(); display.setTextSize(1); display.setTextColor(SSD1306_WHITE);
  String title="Upload PAUSED";
  String qLine="Q: "+String(queueCount)+" records pending";
  String dblLine="Dbl-click to resume";
  display.setCursor(oledCenterX(title),0);   display.println(title);
  display.drawLine(0,10,SCREEN_WIDTH,10,SSD1306_WHITE);
  display.setCursor(oledCenterX(qLine),14);  display.println(qLine);
  display.setCursor(oledCenterX(dblLine),26);display.println(dblLine);
  display.display();
  lcdPrint("Upload PAUSED","Q:"+String(queueCount));
}

// ============================================================
// CAPTIVE PORTAL
// ============================================================
const char captivePortalHTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html><head>
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>RFID Setup</title>
<style>
body{font-family:Arial,sans-serif;background:linear-gradient(135deg,#667eea,#764ba2);min-height:100vh;display:flex;justify-content:center;align-items:center;padding:20px;margin:0}
.box{background:rgba(255,255,255,.95);padding:28px;border-radius:10px;max-width:380px;width:100%}
h1{color:#333;text-align:center;margin-bottom:24px;font-size:1.3em}
label{display:block;margin-bottom:4px;color:#555;font-weight:bold;font-size:.9em}
input{width:100%;padding:10px;border:2px solid #ddd;border-radius:5px;font-size:15px;box-sizing:border-box;margin-bottom:14px}
button{width:100%;padding:12px;border:none;border-radius:5px;font-size:15px;font-weight:bold;cursor:pointer;color:#fff}
.btn-connect{background:#667eea}.btn-scan{background:#38a169;margin-bottom:10px}
.net{max-height:180px;overflow-y:auto;border:1px solid #ddd;border-radius:5px;margin-bottom:12px}
.net-item{padding:9px 10px;border-bottom:1px solid #eee;cursor:pointer;font-size:.9em}
.net-item:hover{background:#f5f5f5}
.msg{margin-top:14px;padding:9px;border-radius:5px;text-align:center;display:none;font-size:.9em}
.ok{background:#d4edda;color:#155724}.err{background:#f8d7da;color:#721c24}
</style></head><body>
<div class="box">
<h1>RFID Attendance Setup</h1>
<button class="btn-scan" onclick="scan()">Scan Networks</button>
<div id="nets" class="net" style="display:none"></div>
<label>WiFi SSID</label><input id="s" placeholder="Blank = keep current">
<label>Password</label><input type="password" id="p" placeholder="Password">
<label>API URL</label><input id="u" placeholder="Blank = keep current">
<label>API Key</label><input type="password" id="k" placeholder="Blank = keep current">
<button id="cb" class="btn-connect" onclick="connect()">Connect & Save</button>
<div id="msg" class="msg"></div>
</div>
<script>
function scan(){fetch('/scan').then(r=>r.json()).then(nets=>{const d=document.getElementById('nets');d.style.display='block';d.innerHTML='';nets.forEach(n=>{const i=document.createElement('div');i.className='net-item';i.textContent=n.ssid+' ('+n.rssi+'dBm)';i.onclick=()=>{document.getElementById('s').value=n.ssid};d.appendChild(i);});})}
function connect(){const s=document.getElementById('s').value,p=document.getElementById('p').value;const b=document.getElementById('cb');b.disabled=true;b.textContent='Connecting...';const fd=new URLSearchParams();fd.append('ssid',s);fd.append('password',p);fd.append('url',document.getElementById('u').value);fd.append('key',document.getElementById('k').value);fetch('/connect',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:fd}).then(r=>r.json()).then(d=>{if(d.success){show('Saved! Restarting...','ok');b.textContent='Saved!';}else{show('Failed: '+d.message,'err');b.disabled=false;b.textContent='Connect & Save';}}).catch(()=>{show('Error','err');b.disabled=false;b.textContent='Connect & Save';});}
function show(m,t){const d=document.getElementById('msg');d.textContent=m;d.className='msg '+t;d.style.display='block';}
window.onload=scan;
</script></body></html>
)rawliteral";

// /api.cfg: line 1 = URL, line 2 = key
static String normalizeApiUrl(String u) {
  u.trim();
  while (u.endsWith("/")) u.remove(u.length() - 1);
  return u;
}

void loadApiConfig() {
  File f = SD.open(FILE_API_CFG, FILE_READ);
  if (!f) return;
  String u = f.readStringUntil('\n');
  String k = f.readStringUntil('\n');
  f.close();
  u = normalizeApiUrl(u);
  k.trim();
  if (u.length()) scriptUrl = u;
  if (k.length()) deviceApiKey = k;
}

bool saveApiConfig(const String& u, const String& k) {
  String nextUrl = scriptUrl;
  String nextKey = deviceApiKey;
  if (u.length()) nextUrl = normalizeApiUrl(u);
  if (k.length()) {
    nextKey = k;
    nextKey.trim();
  }

  SD.remove(FILE_API_CFG);
  File f = SD.open(FILE_API_CFG, FILE_WRITE);
  if (!f) {
    Serial.println("ERROR: cannot open " FILE_API_CFG " for writing");
    return false;
  }
  size_t w1 = f.println(nextUrl);
  size_t w2 = f.println(nextKey);
  f.flush();
  f.close();

  if (w1 == 0 || w2 == 0 || !SD.exists(FILE_API_CFG)) {
    Serial.println("ERROR: failed writing " FILE_API_CFG);
    return false;
  }

  scriptUrl = nextUrl;
  deviceApiKey = nextKey;
  Serial.println("API config saved to SD: " + scriptUrl);
  return true;
}

void handlePortalRoot()     { server.send(200,"text/html",captivePortalHTML); }
void handlePortalNotFound() {
  server.sendHeader("Location","http://192.168.4.1",true);
  server.send(302,"text/plain","");
}
void handlePortalScan() {
  int n=WiFi.scanNetworks();
  StaticJsonDocument<2048> doc; JsonArray arr=doc.to<JsonArray>();
  for(int i=0;i<n;i++){
    JsonObject o=arr.createNestedObject();
    o["ssid"]=WiFi.SSID(i); o["rssi"]=WiFi.RSSI(i);
  }
  String r; serializeJson(doc,r); server.send(200,"application/json",r);
}
void handlePortalConnect() {
  String ns = server.arg("ssid");
  String np = server.arg("password");
  String nu = normalizeApiUrl(server.arg("url"));
  String nk = server.arg("key");
  ns.trim();
  nk.trim();

  StaticJsonDocument<192> doc;
  if (nu.length() && (!nu.startsWith("https://") || nu.indexOf('?') >= 0 || nu.indexOf(' ') >= 0)) {
    doc["success"] = false;
    doc["message"] = "API URL must be https:// base URL (no ? or spaces)";
    String r; serializeJson(doc, r); server.send(200, "application/json", r);
    return;
  }

  if (nu.length() || nk.length()) {
    if (!saveApiConfig(nu, nk)) {
      doc["success"] = false;
      doc["message"] = "Could not save API settings (SD write error)";
      String r; serializeJson(doc, r); server.send(200, "application/json", r);
      return;
    }
  }

  if (ns.length() == 0 && ssid.length() == 0) {
    doc["success"] = false;
    doc["message"] = "SSID empty";
    String r; serializeJson(doc, r); server.send(200, "application/json", r);
    return;
  }

  if (ns.length() == 0) {
    doc["success"] = true;
    doc["message"] = "API saved! Restarting...";
    String r; serializeJson(doc, r); server.send(200, "application/json", r);
    for (int i = 0; i < 10; i++) { server.handleClient(); delay(100); }
    ESP.restart();
    return;
  }

  ssid = ns;
  password = np;
  saveWiFiConfig(ns.c_str(), np.c_str());
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(CAPTIVE_PORTAL_SSID, apPassword.c_str());
  WiFi.begin(ns.c_str(), np.c_str());
  int tries = 0;
  while (WiFi.status() != WL_CONNECTED && tries < 30) { delay(500); tries++; }

  if (WiFi.status() == WL_CONNECTED) {
    doc["success"] = true;
    doc["message"] = "Connected! Restarting...";
    String r; serializeJson(doc, r); server.send(200, "application/json", r);
    for (int i = 0; i < 10; i++) { server.handleClient(); delay(100); }
    displayMessage("WiFi Saved!", "Restarting...", false);
    sndWiFiConnected(); ledWiFiConnected();
    delay(800);
    ESP.restart();
    return;
  }

  doc["success"] = false;
  doc["message"] = "API/WiFi saved, but couldn't connect. Check password & restart.";
  WiFi.mode(WIFI_AP);
  WiFi.softAP(CAPTIVE_PORTAL_SSID, apPassword.c_str());
  sndError(); ledUploadFail();
  String r; serializeJson(doc, r); server.send(200, "application/json", r);
}

void startCaptivePortal() {
  if(isCaptivePortal){ Serial.println("startCaptivePortal: already running"); return; }
  Serial.println("Starting captive portal...");
  WiFi.disconnect(false,true); delay(200);
  WiFi.mode(WIFI_OFF); delay(300);
  WiFi.mode(WIFI_AP);  delay(100);
  WiFi.softAP(CAPTIVE_PORTAL_SSID,apPassword.c_str());
  delay(200);
  isCaptivePortal=true; portalStartTime=millis();
  server.on("/",        handlePortalRoot);
  server.on("/scan",    handlePortalScan);
  server.on("/connect", HTTP_POST, handlePortalConnect);
  server.onNotFound(handlePortalNotFound);
  server.begin();
  displayMessage("SETUP MODE",
    "WiFi:\n"+String(CAPTIVE_PORTAL_SSID)+
    "\nPw: "+apPassword+
    "\nVisit:\n192.168.4.1",false);
  sndAPMode(); ledAPMode();
  Serial.println("Captive portal ready on 192.168.4.1");
}

// FIX #15: setup mode can be entered by accident (e.g. a false long-hold
// trigger). If the device already has a saved WiFi network, a second long
// hold while in setup mode cancels it and reconnects to that saved network
// instead of leaving the device stuck in AP mode until a manual restart.
void exitCaptivePortal() {
  if(!isCaptivePortal){ Serial.println("exitCaptivePortal: not running"); return; }
  Serial.println("Exiting captive portal — reconnecting to saved WiFi...");
  server.stop();
  WiFi.softAPdisconnect(true); delay(200);
  WiFi.mode(WIFI_OFF); delay(300);
  WiFi.mode(WIFI_STA);
  if(ssid.length() > 0){
    WiFi.begin(ssid.c_str(), password.c_str());
  }
  isCaptivePortal = false;
  disconnectSince = 0; wasOffline = false;   // let the normal WiFi watchdog re-evaluate cleanly
  displayMessage("Setup Cancelled","Reconnecting...",false);
  sndWiFiConnected(); ledWiFiConnected();
  delay(600);
}

// ============================================================
// BUTTON HANDLER
// ============================================================
void showStatusScreen() {
  bool up = (WiFi.status() == WL_CONNECTED);
  String ssidLine = up ? WiFi.SSID() : String("Disconnected");
  String ipLine    = up ? WiFi.localIP().toString() : String("-");
  displayMessage(ssidLine, "IP: " + ipLine +
                            "\nStudents: " + String(studentCount) +
                            "\nQueue: " + String(queueCount) +
                            "\nBuzz: " + lastSound +
                            "\n" + String((millis()-lastSoundAt)/1000) + "s ago", false);
  delay(4000);
}

void handleButtonEvent(BtnEvent ev) {
  if (ev == BTN_NONE) return;
  Serial.println("[BTN] Event: " + String(ev));

  switch (ev) {
    case BTN_SINGLE:
      Serial.println("[BTN] Single click -> status info");
      showStatusScreen();
      break;

    case BTN_DOUBLE:
      uploadPaused = !uploadPaused;
      if (uploadPaused) {
        Serial.println("[BTN] Upload PAUSED");
        displayUploadPaused(); sndUploadPaused(); ledUploadPaused();
      } else {
        Serial.println("[BTN] Upload RESUMED");
        displayMessage("Upload Resumed","Will retry soon",false);
        sndUploadResumed(); ledUploadResumed(); delay(1000);
      }
      break;

    case BTN_TRIPLE:
      Serial.println("[BTN] Triple click -> force whitelist refresh");
      if (WiFi.status()==WL_CONNECTED && checkAndSetInternet()) {
        displayMessage("Whitelist","Refreshing...",false);
        sndUploadRetry();
        bool ok = fetchWhitelistFromServer();
        lastWhitelistFetchFailed = !ok;   // FIX #14
        lastWhitelistAttempt = millis();
        if (ok) lastWhitelistRefresh = millis();
        else { displayMessage("Refresh Failed","Check connection",false); sndUploadFail(); ledUploadFail(); delay(1000); }
      } else {
        displayMessage("No Internet","Can't refresh now",false);
        sndUploadFail(); ledUploadFail(); delay(1000);
      }
      break;

    case BTN_QUAD:
      testMode = !testMode;
      Serial.println(testMode
        ? "[BTN] Quad click -> TEST MODE ON (scans will NOT mark attendance)"
        : "[BTN] Quad click -> TEST MODE OFF (normal scanning resumed)");
      displayTestModeToggle(testMode);
      if (testMode) { sndTestModeOn();  ledAlternateBlink(2,150); }
      else          { sndTestModeOff(); ledAlternateBlink(2,150); }
      break;

    case BTN_HOLD_CLICK:
      Serial.println("[BTN] Hold+tap -> force upload");
      if (queueCount==0) {
        displayMessage("Upload","Queue empty",false); delay(800);
      } else if (WiFi.status()==WL_CONNECTED && checkAndSetInternet()) {
        displayMessage("Upload","Forcing upload...",false);
        sndUploadRetry();
        uploadQueueToServer();
      } else {
        displayMessage("No Internet","Can't upload now",false);
        sndUploadFail(); ledUploadFail(); delay(1000);
      }
      break;

    case BTN_HOLD_LONG:
      // FIX #15: same gesture now exits setup mode if it was entered by
      // mistake and a saved WiFi network already exists.
      if (isCaptivePortal) {
        if (ssid.length() > 0) {
          Serial.println("[BTN] Long hold in setup -> cancel, return to normal");
          exitCaptivePortal();
        } else {
          Serial.println("[BTN] Long hold in setup -> no saved WiFi, must finish setup");
          displayMessage("No Saved WiFi","Finish setup first",false); delay(1000);
        }
      } else {
        Serial.println("[BTN] Long hold -> launching setup portal");
        displayMessage("Setup Mode","Launching portal...",false);
        delay(300);
        startCaptivePortal();
      }
      break;

    default: break;
  }

  // A finger still down after a blocking action shouldn't bleed into the next gesture
  btn.count = 0;
  if (btn.down) btn.longFired = true;
}

// ============================================================
// SETUP
// ============================================================
void setup() {
  Serial.begin(115200);
  Serial.println("\n==============================================");
  Serial.println("  RFID Attendance System V6.15");
  Serial.println("==============================================\n");

  pinMode(SS_PIN,        OUTPUT); digitalWrite(SS_PIN,        HIGH);
  pinMode(SD_CS_PIN,     OUTPUT); digitalWrite(SD_CS_PIN,     HIGH);
  pinMode(LED_GREEN_PIN, OUTPUT); digitalWrite(LED_GREEN_PIN, LOW);
  pinMode(LED_RED_PIN,   OUTPUT); digitalWrite(LED_RED_PIN,   LOW);
  pinMode(BUZZER_PIN,    OUTPUT); digitalWrite(BUZZER_PIN,    LOW);
  pinMode(BTN_PIN,       INPUT_PULLUP);

  Wire.begin(21, 22);

  if(!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)){
    Serial.println("OLED fail"); for(;;);
  }
  display.clearDisplay(); display.display();

  lcd.init(); lcd.backlight(); lcd.clear();

  displaySplash();
  delay(2000);

  // ── VSPI — MFRC522 ──
  SPI.begin(18, 19, 23, SS_PIN);
  mfrc522.PCD_Init(); delay(100);
  {
    byte ver = mfrc522.PCD_ReadRegister(mfrc522.VersionReg);
    if(ver==0x00||ver==0xFF){
      displayMessage("RFID Error","Check wiring!",false);
      sndError(); ledUnknownCard(); delay(3000);
    } else {
      Serial.println("MFRC522 v0x" + String(ver, HEX));
    }
  }

  // ── HSPI — SD card ──
  digitalWrite(SS_PIN, HIGH);
  delay(100);
  hspi.begin(SD_SCK_PIN, SD_MISO_PIN, SD_MOSI_PIN, SD_CS_PIN);
  delay(100);
  bool sdOk = false;
  for(int attempt = 0; attempt < 5; attempt++){
    Serial.printf("SD init attempt %d...\n", attempt+1);
    if(SD.begin(SD_CS_PIN, hspi, 1000000)){ sdOk = true; break; }
    SD.end();
    delay(500);
  }
  if(!sdOk){
    Serial.println("SD FAILED after 5 attempts");
    displayMessage("SD Error","Insert SD card!",false);
    sndError();
    for(;;){ ledRed(200); delay(300); }
  }
  Serial.println("SD card initialised on HSPI");

  initFS();
  loadApPassword();

  // FIX #4: read studentCount AFTER SD is confirmed ready
  loadApiConfig();
  studentCount = getWhitelistCount();
  Serial.println("Cached students on SD: " + String(studentCount));

  rtcAvailable = initRTC();
  loadWiFiConfig();
  initQueue();

  // ---- Wi-Fi ----
  if(ssid.length()>0){
    displayBoot("Connecting WiFi",ssid);
    WiFi.mode(WIFI_STA);
    WiFi.begin(ssid.c_str(),password.c_str());
    int att=0;
    while(WiFi.status()!=WL_CONNECTED&&att<30){
      delay(500); att++;
      if(att%6==0) displayBoot("WiFi...",String(att)+"/30");
    }
    if(WiFi.status()==WL_CONNECTED){
      Serial.println("WiFi OK: "+WiFi.localIP().toString());
      displayMessage("WiFi OK",WiFi.localIP().toString(),false);
      sndWiFiConnected(); ledWiFiConnected();
      // FIX #2: syncRTCFromNTP calls checkAndSetInternet() internally
      syncRTCFromNTP();
      // FIX #10: attempt upload whenever WiFi is up, not only when the cached
      // hasInternet flag is true — uploadQueueToServer() now handles a genuine
      // no-connectivity case gracefully on its own.
      if(queueCount>0){
        displayMessage("Recovering","Uploading "+String(queueCount)+" records",false);
        uploadQueueToServer();
      }
      delay(300);
      if(hasInternet && queueCount==0){
        // Boot fetch: only if internet confirmed and queue empty
        bool ok = fetchWhitelistFromServer();
        lastWhitelistFetchFailed = !ok;   // FIX #14
        if(ok){
          // studentCount already updated inside fetchWhitelistFromServer
          lastWhitelistRefresh = millis();
        } else {
          // FIX #4: keep SD count; set attempt timer so loop retries after WHITELIST_RETRY_MS
          Serial.println("Boot fetch failed — using cached " + String(studentCount) + " students");
        }
        // FIX #3: always mark attempt so loop won't fire immediately
        lastWhitelistAttempt = millis();
      } else if(!hasInternet){
        displayMessage("No Internet",
          studentCount>0?"Using cached\n"+String(studentCount)+" students"
                        :"No whitelist!\nNeed internet",false);
        delay(2500);
      }
      delay(800);
    } else {
      Serial.println("WiFi failed — running offline");
      displayMessage("WiFi Failed",
        studentCount>0?"Offline OK\n"+String(studentCount)+" students"
                      :"No whitelist!\nSetup required",false);
      sndWiFiLost(); ledWiFiLost(); delay(2500);
      if(studentCount==0) startCaptivePortal();
    }
  } else {
    displayMessage("No WiFi Config","Starting setup...",false);
    delay(1500);
    startCaptivePortal();
  }

  // FIX #3: lastWhitelistRefresh is only 0 if we never attempted a fetch
  // (no internet at all on boot).  That correctly triggers loop() to retry.
  // If we did attempt (even failed), lastWhitelistAttempt is set and
  // loop() uses WHITELIST_RETRY_MS to pace retries.
  if(lastWhitelistRefresh == 0 && lastWhitelistAttempt == 0 && !hasInternet){
    // truly no internet — leave at 0 so loop retries as soon as internet appears
  }

  lastBatchUpload   = millis();
  lastUploadAttempt = millis();

  // FIX #13: no DS3231 AND no NTP-derived software time either (no WiFi,
  // or WiFi with no internet) — there is no usable time source at all.
  // Halt rather than log attendance with meaningless/zeroed timestamps.
  if(!isCaptivePortal && !rtcAvailable && !timeAvailable()){
    Serial.println("No DS3231 and no NTP time source — cannot initiate");
    displayMessage("Cannot Initiate","No RTC.\nNeed WiFi+Internet",false);
    sndError();
    for(;;){ ledRed(200); delay(300); }
  }

  if(!isCaptivePortal){
    Serial.println("Ready. Students="+String(studentCount)+" Queue="+String(queueCount));
    displayIdle();
    sndBootReady();
    ledBootReady();
  }
  btnTicker.attach_ms(10, sampleButton);
}

// ============================================================
// LOOP
// ============================================================
void loop() {
  unsigned long now = millis();

  static int shownCount = 0;
  if(btn.count != shownCount){
    shownCount = btn.count;
    if(shownCount > 0){
      const char* names[] = {"Status","Pause/Resume","Whitelist","Test mode","Force upload"};
      displayMessage("Presses: "+String(shownCount), shownCount<=5 ? names[shownCount-1] : "Nothing",false);
      scanResultUntil = millis() + BTN_PRESS_GAP_MS + 200;
    }
  }

  BtnEvent ev = btn.poll();
  handleButtonEvent(ev);

  // ---- Captive portal mode ----
  if(isCaptivePortal){
    server.handleClient();
    static unsigned long lastAnim=0;
    if(now-lastAnim>2000){
      lastAnim=now;
      displayMessage("SETUP MODE",
        "WiFi:\n"+String(CAPTIVE_PORTAL_SSID)+
        "\nPw: "+apPassword+
        "\nVisit: 192.168.4.1",false);
    }
    // FIX #8: don't fall through to idle display in portal mode
    return;
  }

  // ---- Wi-Fi watchdog ----
  // FIX #12: don't declare WiFi "lost" on a single momentary status blip —
  // require it to stay disconnected for WIFI_OFFLINE_CONFIRM_MS first. This
  // stops short signal drops from triggering a full lost/reconnect cycle
  // (with its internet check + NTP sync + upload attempt) over and over.
  if(WiFi.status()!=WL_CONNECTED){
    if(disconnectSince==0) disconnectSince=now;
    if(!wasOffline && (now-disconnectSince)>=WIFI_OFFLINE_CONFIRM_MS){
      wasOffline=true; wifiLostAt=now; hasInternet=false; sndWiFiLost(); ledWiFiLost();
      displayMessage("WiFi Lost","Saving offline",false); scanResultUntil=millis()+3000;
    }
    if(wasOffline && now-wifiLostAt>WIFI_RECONNECT_MS){ WiFi.reconnect(); wifiLostAt=now; }
  } else {
    disconnectSince=0;
    if(wasOffline){
      wasOffline=false;
      sndWiFiConnected(); ledWiFiConnected();
      syncRTCFromNTP();  // FIX #2: sets hasInternet internally
      // FIX #10: try the upload regardless of the cached hasInternet result —
      // uploadQueueToServer() now handles a genuine no-connectivity case on its own.
      if(queueCount>0&&!uploadPaused){
        displayMessage("WiFi Restored","Uploading "+String(queueCount)+" offline records",false);
        uploadQueueToServer(); delay(500);
      }
    }
  }

  // FIX #2/#11: periodic independent internet recheck.
  // Normally every INTERNET_CHECK_MS (90s), but every INTERNET_CHECK_FAST_MS
  // (5s) whenever a queue is pending, so a returning connection is detected
  // — and the queue uploaded — within seconds instead of up to 90s later.
  unsigned long internetCheckInterval = (queueCount>0) ? INTERNET_CHECK_FAST_MS : INTERNET_CHECK_MS;
  if(WiFi.status()==WL_CONNECTED && (now - lastInternetCheck > internetCheckInterval)){
    bool prev = hasInternet;
    checkAndSetInternet();
    if(!prev && hasInternet){
      Serial.println("Internet restored (periodic check)");
    }
  }

  // FIX #13: periodic resync of the NTP-derived software clock (no DS3231).
  // millis() drifts more than a dedicated RTC crystal, so refresh it
  // regularly while online to keep it acting like a real DS3231.
  // FIX #15: resync both DS3231 and software clock; retry each minute if untrusted
  verifyRTC();
  unsigned long resyncEvery = (rtcAvailable && !rtcTrusted) ? 60000UL : SOFTCLOCK_RESYNC_MS;
  if(WiFi.status()==WL_CONNECTED && hasInternet && (millis() - lastSoftClockResync > resyncEvery)){
    syncRTCFromNTP();
  }
  if(millis() - lastFloorSave > 600000UL) saveTimeFloor();

  // ---- Whitelist refresh (FIX #3 #9) ----
  bool wifiUp = (WiFi.status()==WL_CONNECTED);
  bool canNet = wifiUp && hasInternet;

  unsigned long wlNow = millis();
  if(canNet){
      bool refreshDue = (lastWhitelistRefresh != 0) &&
                        (wlNow - lastWhitelistRefresh > WHITELIST_REFRESH_MS);
      // FIX #14: retryDue used to fire off elapsed time alone, so a SUCCESSFUL
      // fetch still got re-triggered every WHITELIST_RETRY_MS (15 min) forever,
      // instead of waiting the full WHITELIST_REFRESH_MS (6 hr). Now it only
      // fires early when we've never attempted a fetch, or the last attempt failed.
      bool retryDue   = (lastWhitelistAttempt == 0) ||
                        (lastWhitelistFetchFailed &&
                         (wlNow - lastWhitelistAttempt > WHITELIST_RETRY_MS));

      if(refreshDue || retryDue){
        lastWhitelistAttempt = wlNow;
          bool ok = fetchWhitelistFromServer();
          lastWhitelistFetchFailed = !ok;      // FIX #14
          if(ok) lastWhitelistRefresh = now;
    }
  }

  // ---- Background upload ----
  bool canUpload  = wifiUp && hasInternet && !uploadPaused;

  unsigned long upNow = millis();   // fresh — same reason as wlNow above
  bool idle    = (lastScanTime==0) || (upNow - lastScanTime >= UPLOAD_IDLE_MS);
  bool due     = idle || queueCount >= UPLOAD_BATCH || (upNow - lastBatchUpload >= SAFETY_DUMP_MS);
  bool retryOk = !lastUploadFailed || (upNow - lastBatchUpload >= UPLOAD_RETRY_MS);

  if(queueCount>0 && canUpload && due && retryOk && upNow > scanResultUntil && !isUploading){
      displayUploading(queueCount);
      uploadQueueToServer();
  }

  // ---- Card scan ----
  if(!mfrc522.PICC_IsNewCardPresent()){
    // FIX #8: idle display already gated by early return at top of portal block
    static unsigned long lastIdle=0;
    if(now>scanResultUntil&&now-lastIdle>1000){ lastIdle=now; displayIdle(); }
    delay(50); return;
  }
  if(!mfrc522.PICC_ReadCardSerial()){ delay(50); return; }

  String cardUID="";
  for(byte i=0;i<mfrc522.uid.size;i++){
    if(mfrc522.uid.uidByte[i]<0x10) cardUID+="0";
    cardUID+=String(mfrc522.uid.uidByte[i],HEX);
  }
  cardUID.toUpperCase();

  if(cardUID==lastCardUID&&(now-lastScanTime)<SCAN_COOLDOWN){
    mfrc522.PICC_HaltA(); mfrc522.PCD_StopCrypto1(); return;
  }
  lastCardUID  = cardUID;
  lastScanTime = now;
  mfrc522.PICC_HaltA();
  mfrc522.PCD_StopCrypto1();

  // Serial-only scan timing log (detection -> attendance marked)
  unsigned long scanStartMs = now;
  Serial.println("[SCAN] Card detected at "+getCurrentTimeStr()+"  (millis="+String(scanStartMs)+")");

  displayCardScanned(cardUID);
  if(testMode){
    testModeScan(cardUID);
  } else {
    bool ok = processAttendanceFast(cardUID);
    if(ok){
      Serial.println("[SCAN] Attendance marked at "+getCurrentTimeStr()+
                      "  (elapsed "+String(millis()-scanStartMs)+"ms)");
    } else {
      Serial.println("[SCAN] Attendance NOT marked (see reason above)  (elapsed "
                      +String(millis()-scanStartMs)+"ms)");
    }
  }
  scanResultUntil = millis()+1500;
}
