// Pocket Squatch on the Waveshare ESP32-S3-Touch-LCD-4B.
//
// The board's counterpart of pc/main.cpp: it owns the panel, touch, flash and the real
// clock, and hands the same sim and scene the same things the PC does. Touch events and
// milliseconds go into the scene, real seconds go into Sim::tick(), and the scene draws
// each frame into the frame buffer that isn't on screen.
#include <cstdio>
#include <cstring>
#include <ctime>

#include "audio.hpp"
#include "board.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "cloud.hpp"
#include "ota.hpp"
#include "power.hpp"
#include "radio.hpp"
#include "squatch/canvas.hpp"
#include "squatch/scene.hpp"
#include "squatch/sim.hpp"
#include "storage.hpp"
#include "walltime.hpp"
#include "weatherfetch.hpp"
#include "wifisetup.hpp"
#include "wifiscan.hpp"

using namespace squatch;

namespace {

const char* TAG = "squatch";
constexpr int64_t kAutosaveSecs = 5 * 60;  // plus right after every care action
constexpr int kMaxFingers = 2;
constexpr uint32_t kBatteryEveryMs = 2000;
constexpr uint32_t kSettingsSaveAfterMs = 3000;  // after the last change, so each tap isn't a flash write
constexpr uint32_t kDarkPollMs = 100;            // how often touch is checked while the screen is off
constexpr uint32_t kKeyEveryMs = 100;            // the PWR key, asked of the power chip
// The setup hotspot's name, shown on the Wi-Fi page and on the phone.
#if CONFIG_SQUATCH_PET_HORSE
constexpr const char* kHotspotName = "POCKET-PONY";
#else
constexpr const char* kHotspotName = "POCKET-SQUATCH";
#endif

// Charge currents for the battery each board is usually fitted with. The AXP2101's own
// default is over an amp, far too strong for these small cells.
#if CONFIG_SQUATCH_BOARD_AMOLED_18 || CONFIG_SQUATCH_BOARD_AMOLED_175
constexpr int kChargeMa = 150, kTrickleMa = 25;  // pocket-tank's setting for the 1.8's ~200 mAh cell
constexpr bool kAudioRail = true;  // the codec's analog side is on the AXP2101's ALDO1
#else
constexpr bool kAudioRail = false;
constexpr int kChargeMa = 300, kTrickleMa = 50;  // gentle enough for a cell of 300 mAh or more
#endif

#if CONFIG_SQUATCH_PET_HORSE
Sim gSim(Tuning::quickToTrust());  // a foal warms up in hours, not days
#else
Sim gSim;
#endif
bool gHavePower = false;  // the AXP2101 answered
Scene gScene(gSim);

uint32_t millis() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }

// ---- sleep. While the screen is on, two power-management locks keep the processor at full
// speed and out of light sleep. With the screen off they're let go: between touch checks the
// chip slows right down and naps (automatic light sleep), and the AMOLED panel sleeps too.
#if CONFIG_PM_ENABLE
esp_pm_lock_handle_t gFullSpeed = nullptr, gNoNap = nullptr;
#endif
bool gPanelAwake = true;
int64_t gDarkSince = 0;

void sleepInit() {
#if CONFIG_PM_ENABLE
    esp_pm_config_t pm{};
    pm.max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ;
    pm.min_freq_mhz = 40;
    pm.light_sleep_enable = true;
    esp_err_t err = esp_pm_configure(&pm);
    esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "screen on", &gFullSpeed);
    esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "screen on", &gNoNap);
    esp_pm_lock_acquire(gFullSpeed);
    esp_pm_lock_acquire(gNoNap);
    ESP_LOGI(TAG, "power management %s", err == ESP_OK ? "on: sleeps while the screen is off" : esp_err_to_name(err));
#else
    ESP_LOGI(TAG, "power management not built in: no sleep with the screen off");
#endif
}

void screenSleep() {
    board_backlight(0);
    board_display_power(false);
    gPanelAwake = false;
    gDarkSince = esp_timer_get_time();
#if CONFIG_PM_ENABLE
    esp_pm_lock_release(gNoNap);
    esp_pm_lock_release(gFullSpeed);
#endif
    ESP_LOGI(TAG, "screen off: sleeping between touch checks");
}

void screenWake() {
    if (gPanelAwake) return;
#if CONFIG_PM_ENABLE
    esp_pm_lock_acquire(gFullSpeed);
    esp_pm_lock_acquire(gNoNap);
#endif
    board_display_power(true);
    gPanelAwake = true;
    ESP_LOGI(TAG, "screen on after %lld s dark", (esp_timer_get_time() - gDarkSince) / 1000000);
}

// Noon on the build date: a stand-in "now" for a first egg when the clock is unknown.
int64_t buildDate() {
    static const char* kMonths = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char mon[4] = {};
    int day = 1, year = 2026;
    std::sscanf(__DATE__, "%3s %d %d", mon, &day, &year);
    const char* at = std::strstr(kMonths, mon);
    std::tm t{};
    t.tm_year = year - 1900;
    t.tm_mon = at ? static_cast<int>(at - kMonths) / 3 : 0;
    t.tm_mday = day;
    t.tm_hour = 12;
    t.tm_isdst = -1;
    return static_cast<int64_t>(std::mktime(&t));  // local time; the time zone is set by now
}

// Turns the touch controller's fingers (each with its own track number) into the scene's
// finger 0 and 1, with Down, Move and Up events.
class Fingers {
public:
    void update(const board_touch_t* pts, int n, uint32_t ms) {
        bool matched[kMaxFingers] = {};
        for (Slot& s : slots_) {
            if (!s.down) continue;
            int i = find(pts, n, s.track);
            if (i < 0) {
                s.down = false;
                send(TouchPhase::Up, s, ms);
                continue;
            }
            matched[i] = true;
            if (pts[i].x != s.x || pts[i].y != s.y) {
                s.x = pts[i].x;
                s.y = pts[i].y;
                send(TouchPhase::Move, s, ms);
            }
        }
        for (int i = 0; i < n; i++) {
            if (matched[i]) continue;
            for (Slot& s : slots_) {
                if (s.down) continue;
                s = Slot{true, pts[i].track, pts[i].x, pts[i].y, s.id};
                send(TouchPhase::Down, s, ms);
                break;
            }
        }
    }

private:
    struct Slot {
        bool down;
        uint8_t track;
        int16_t x, y;
        uint8_t id;
    };

    static int find(const board_touch_t* pts, int n, uint8_t track) {
        for (int i = 0; i < n; i++)
            if (pts[i].track == track) return i;
        return -1;
    }

    static void send(TouchPhase ph, const Slot& s, uint32_t ms) { gScene.touch(TouchEvent{ph, s.id, s.x, s.y, ms}); }

    Slot slots_[kMaxFingers] = {{false, 0, 0, 0, 0}, {false, 0, 0, 0, 1}};
};

void showMessage(const char* text) {
    Canvas c(board_draw_buffer(), BOARD_WIDTH, BOARD_HEIGHT);
    c.clear(0x0B1026);
    c.text(BOARD_WIDTH / 2, BOARD_HEIGHT / 2 - 7, text, 2, 0xF3EBD9, Align::Center);
    board_present();
    board_backlight(gScene.brightnessPercent());
}

// Load the pet and catch up on the time the board was off, or lay a first egg.
void startPet() {
    State saved;
    {  // the owner's name from the setup page
        char owner[24];
        storage::ownerName(owner, sizeof owner);
        gScene.setOwnerName(owner);
    }
    {  // bedtime from the setup page, before any catching up
        int bed, wake;
        if (storage::bedtime(bed, wake)) gSim.setSleepHours(bed, wake);
    }
    if (storage::loadPet(saved)) {
        if (!walltime::known()) {
            // The RTC lost the time and the network didn't help: carry on from the save
            // rather than from 1970. A later network sync moves the clock forward.
            walltime::assume(saved.now);
            ESP_LOGW(TAG, "clock unknown: resuming from the save's time");
        }
        gSim.mutableState() = saved;
        gSim.mutableState().tzOffset = walltime::tzOffset();
        int64_t now = time(nullptr);
        if (now > saved.now) gSim.tick(now - saved.now);
        ESP_LOGI(TAG, "loaded: %s, generation %u", toString(gSim.state().stage),
                 static_cast<unsigned>(gSim.state().generation));
        return;
    }

    // A new egg should hatch on the real date, so give the network a moment to set the clock.
    char ssid[33], pass[65];
    if (!walltime::known() && storage::wifiCredentials(ssid, sizeof ssid, pass, sizeof pass)) {
        showMessage("SETTING THE CLOCK");
        for (int i = 0; i < 300 && !walltime::known(); i++) vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (!walltime::known()) {
        walltime::assume(buildDate());
        ESP_LOGW(TAG, "clock unknown: starting the egg on the build date");
    }
    uint64_t seed = (static_cast<uint64_t>(esp_random()) << 32) | esp_random();
    gSim.newGame(time(nullptr), walltime::tzOffset(), seed);
    storage::savePet(gSim.state());
    ESP_LOGI(TAG, "a new egg");
}

void gameLoop(void*) {
    Fingers fingers;
    int64_t lastWall = time(nullptr);
    int64_t lastSave = lastWall, lastTz = lastWall;
    uint32_t statsFrom = millis();
    uint32_t frames = 0, drawMs = 0;
    uint32_t lastBattery = 0;
    power::Battery battery{false, -1, false, false};
    int lit = -1;                // the panel's brightness now, in percent
    uint32_t settingsDirty = 0;  // when the settings last changed and weren't saved yet
    uint32_t lastKey = 0, lastOtaTick = 0;
    wifisetup::State wifiShown = wifisetup::State::Idle;

    for (;;) {
        const uint32_t ms = millis();

        board_touch_t pts[kMaxFingers];
        fingers.update(pts, board_read_touch(pts, kMaxFingers), ms);

        // Real seconds into the sim. If the clock is set backwards, the pet just waits.
        const int64_t wall = time(nullptr);
        if (wall > lastWall) gSim.tick(wall - lastWall);
        lastWall = wall;
        if (wall - lastTz >= 60) {  // daylight saving changes
            gSim.mutableState().tzOffset = walltime::tzOffset();
            lastTz = wall;
        }

        // The trail map asked for a Wi-Fi scan; its results arrive a couple of seconds later.
        if (gScene.takeScanRequest()) wifiscan::request();
        squatch::Sighting heard[20];
        size_t heardCount = 0;
        if (wifiscan::take(heard, 20, heardCount)) gSim.scoutTrails(heard, heardCount);
        squatch::Weather weather;
        if (weatherfetch::take(weather)) gScene.setWeather(weather);
        if (weatherfetch::takeTownChanged()) {
            storage::Location here;
            if (storage::loadLocation(here)) gScene.setWifiTown(here.name);
            gSim.mutableState().tzOffset = walltime::tzOffset();
        }

        if (gHavePower && (lastBattery == 0 || ms - lastBattery >= kBatteryEveryMs)) {
            lastBattery = ms ? ms : 1;
            if (power::read(battery)) gScene.setBattery(battery.present ? battery.percent : -1, battery.charging);
        }

        // PWR key: a press turns the screen off or on; a 1.5 s hold saves and switches off.
        if (gHavePower && ms - lastKey >= kKeyEveryMs) {
            lastKey = ms;
            switch (power::pollKey()) {
                case power::Key::Short:
                    if (gScene.screenOff()) gScene.wake();
                    else gScene.screenOffNow();
                    break;
                case power::Key::Long:
                    screenWake();  // to show the goodbye
                    storage::savePet(gSim.state());
                    if (settingsDirty) storage::saveSettings(gScene.settings());
                    ESP_LOGI(TAG, "power key held: saved, switching off");
                    showMessage("SEE YOU SOON");
                    vTaskDelay(pdMS_TO_TICKS(1200));
                    board_backlight(0);
                    ota::keep();
                    power::powerOff();
                    vTaskDelay(pdMS_TO_TICKS(2000));  // on USB the board stays on: carry on
                    lit = -1;
                    break;
                case power::Key::None: break;
            }
        }

        // Wi-Fi setup from the settings: start or stop the hotspot, and pass on how it's going.
        if (gScene.takeWelcomeDone()) storage::setWelcomed();
        if (wifisetup::takeOwnerChanged()) {  // a name from the setup page
            char owner[24];
            storage::ownerName(owner, sizeof owner);
            gScene.setOwnerName(owner);
        }
        if (wifisetup::takeBedtimeChanged()) {  // a new bedtime from the setup page
            int bed, wake;
            if (storage::bedtime(bed, wake)) gSim.setSleepHours(bed, wake);
        }
        if (cloud::takePing()) gScene.startFindMe();  // lost and looked for: light up and call out
        gScene.setSetupPhoneJoined(wifisetup::state() == wifisetup::State::Running && wifisetup::phonesJoined() > 0);
#if CONFIG_SQUATCH_BOARD_AMOLED_175
        {  // Settings > Touch: a measured correction to fold in and keep, or back to the built-in numbers
            Scene::TouchFit fit;
            if (gScene.takeTouchFit(fit)) {
                const board_touch_cal_t c = board_touch_cal_adjust(fit.ax, fit.bx, fit.ay, fit.by);
                const float v[4] = {c.ax, c.bx, c.ay, c.by};
                storage::saveTouchCal(v);
            }
            if (gScene.takeTouchReset()) {
                board_touch_cal_set(nullptr);
                storage::clearTouchCal();
            }
        }
#endif
        if (gScene.takeFactoryReset()) {  // "like new": erase it all and start as out of the box
            ESP_LOGW(TAG, "erasing everything (like new) and restarting");
            ota::keep();  // a restart asked for: not a crash, so no going back to the last build
            storage::eraseAll();
            esp_restart();
        }
        switch (gScene.takeWifiRequest()) {
            case 1: wifisetup::start(kHotspotName); break;
            case 2: wifisetup::cancel(); break;
            case 3: ota::checkNow(); break;
            default: break;
        }

        // Updates over the air: once a night, or when asked; then save and restart into it.
        if (ms - lastOtaTick >= 60000) {
            lastOtaTick = ms;
            const bool batteryOk = !battery.present || battery.charging || battery.percent >= 40;
            cloud::tick(gSim.state(), batteryOk);  // about 2 am
            ota::tick(gScene.screenOff(), batteryOk);  // about 3 am
        }
        switch (ota::state()) {
            case ota::State::Off: break;
            case ota::State::Idle: gScene.setUpdateStatus(Scene::UpdateStatus::Idle, ota::build(), 0); break;
            case ota::State::Checking: gScene.setUpdateStatus(Scene::UpdateStatus::Checking, ota::build(), 0); break;
            case ota::State::UpToDate: gScene.setUpdateStatus(Scene::UpdateStatus::UpToDate, ota::build(), 0); break;
            case ota::State::Downloading:
                gScene.setUpdateStatus(Scene::UpdateStatus::Downloading, ota::build(), ota::percent());
                break;
            case ota::State::Failed: gScene.setUpdateStatus(Scene::UpdateStatus::Failed, ota::build(), 0); break;
            case ota::State::Restarting: gScene.setUpdateStatus(Scene::UpdateStatus::Restarting, ota::build(), 100); break;
        }
        if (ota::restartDue()) {
            storage::savePet(gSim.state());
            storage::saveSettings(gScene.settings());
            if (!gScene.screenOff()) {
                screenWake();
                showMessage("UPDATED! RESTARTING");
                vTaskDelay(pdMS_TO_TICKS(1500));
            }
            esp_restart();
        }
        if (const wifisetup::State ws = wifisetup::state(); ws != wifiShown) {
            char net[33];
            wifisetup::network(net, sizeof net);
            switch (ws) {
                case wifisetup::State::Running: gScene.setWifiStatus(Scene::WifiStatus::SetupRunning, net); break;
                case wifisetup::State::Checking: gScene.setWifiStatus(Scene::WifiStatus::Checking, net); break;
                case wifisetup::State::Failed: {
                    int why = 0, code = 0;
                    wifisetup::failure(why, code);
                    // netjoin::Why and Scene::WifiFail list the same reasons in the same order
                    gScene.setWifiFail(why >= 0 && why <= static_cast<int>(Scene::WifiFail::Other)
                                           ? static_cast<Scene::WifiFail>(why) : Scene::WifiFail::Other, code);
                    gScene.setWifiStatus(Scene::WifiStatus::Failed, net);
                    break;
                }
                case wifisetup::State::Joined: {
                    gScene.setWifiStatus(Scene::WifiStatus::Joined, net);
                    char town[40];
                    wifisetup::town(town, sizeof town);
                    if (town[0]) gScene.setWifiTown(town);
                    gSim.mutableState().tzOffset = walltime::tzOffset();  // a new town may be a new zone
                    char ssid[33], pass[65];
                    if (storage::wifiCredentials(ssid, sizeof ssid, pass, sizeof pass)) walltime::syncFromNetwork(ssid, pass);
                    weatherfetch::start();  // if it wasn't running for want of a network
                    cloud::startPingChecks();
                    State back;
                    if (cloud::takeRestored(back)) {
                        // The pet from its backup, as if home from the boarding stable: fed, clean, and
                        // no older for the time it was away.
                        back.boarding = true;
                        back.boardedSince = back.now;
                        back.now = time(nullptr);
                        back.tzOffset = walltime::tzOffset();
                        gSim.mutableState() = back;
                        gSim.board(false);
                        storage::savePet(gSim.state());
                        char code[24];
                        cloud::code(code, sizeof code);
                        gScene.setBackupCode(code);
                        showMessage("WELCOME BACK!");
                        vTaskDelay(pdMS_TO_TICKS(1500));
                        ESP_LOGI(TAG, "restored from backup %s: %s", code, toString(gSim.state().stage));
                    } else {
                        if (wifisetup::restoreResult() < 0) {
                            showMessage("NO BACKUP WITH THAT CODE");
                            vTaskDelay(pdMS_TO_TICKS(2000));
                        }
                        cloud::backupNow(gSim.state());  // the first backup, now there's a network
                    }
                    break;
                }
                case wifisetup::State::Idle: {  // cancelled: back to what's saved
                    char ssid[33], pass[65];
                    const bool have = storage::wifiCredentials(ssid, sizeof ssid, pass, sizeof pass);
                    gScene.setWifiStatus(have ? Scene::WifiStatus::Saved : Scene::WifiStatus::NotSet, ssid);
                    break;
                }
            }
            wifiShown = ws;
        }

        gScene.update(ms);
        for (Cue c; gScene.takeCue(c);) audio::play(c, gScene.volume(), gScene.voicePitch(c));
        if (gScene.takeSaveRequest() || wall - lastSave >= kAutosaveSecs) {
            storage::savePet(gSim.state());
            lastSave = wall;
        }
        if (gScene.takeSettingsChanged()) settingsDirty = ms ? ms : 1;
        if (settingsDirty && ms - settingsDirty >= kSettingsSaveAfterMs) {
            storage::saveSettings(gScene.settings());
            settingsDirty = 0;
        }

        // Screen off: dark panel, no drawing, and touch checked a little less often.
        // The pet's time, the battery and saves all carry on above.
        if (gScene.screenOff()) {
            if (lit != 0) {
                screenSleep();
                lit = 0;
            }
            vTaskDelay(pdMS_TO_TICKS(kDarkPollMs));
            statsFrom = millis();
            frames = drawMs = 0;
            continue;
        }

        screenWake();  // back from the dark: panel and processor up before drawing
        const uint32_t t0 = millis();
        Canvas canvas(board_draw_buffer(), BOARD_WIDTH, BOARD_HEIGHT);
        gScene.draw(canvas);
        drawMs += millis() - t0;
#if CONFIG_SQUATCH_BOARD_AMOLED_175
        board_round_view(gScene.roundZoomedOut());  // a page open: a little smaller, so its corners show
#endif
        board_present();

        ++frames;
        if (lit != gScene.brightnessPercent()) {  // after a fresh picture, so waking never shows a stale one
            lit = gScene.brightnessPercent();
            board_backlight(lit);
        }
        if (ms - statsFrom >= 10000) {
            if (battery.present)
                ESP_LOGI(TAG, "%.1f fps, %lu ms per draw, battery %d%%%s", frames * 1000.0f / (ms - statsFrom),
                         static_cast<unsigned long>(drawMs / frames), battery.percent,
                         battery.charging ? " (charging)" : (battery.usb ? " (on USB)" : ""));
            else
                ESP_LOGI(TAG, "%.1f fps, %lu ms per draw, no battery", frames * 1000.0f / (ms - statsFrom),
                         static_cast<unsigned long>(drawMs / frames));
            statsFrom = ms;
            frames = drawMs = 0;
        }
    }
}

}  // namespace

extern "C" void app_main(void) {
    storage::init();
    storage::keepBuiltInDefaults();  // so an update without them keeps your Wi-Fi and town
    Scene::Settings settings;
    if (storage::loadSettings(settings)) gScene.setSettings(settings);
#if CONFIG_SQUATCH_FAHRENHEIT
    gScene.setFahrenheit(true);
#endif
#if CONFIG_SQUATCH_PET_HORSE
    gScene.setSpecies(Scene::Species::Horse);
#endif
#if CONFIG_SQUATCH_BOARD_AMOLED_18
    gScene.setBigText(true);  // the 480x480 scene is shown at 368x368 on a 1.8" screen
    gScene.setTouchSlop(36);  // ...so a finger's wobble covers more scene px: about 2 mm, as on the 4" board
#elif CONFIG_SQUATCH_BOARD_AMOLED_175
    gScene.setBigText(true);  // 466x466 on a 1.75" circle: small, like the 1.8"
    gScene.setRound(true);    // ...and round: everything that matters inside the circle
    gScene.setTouchSlop(30);
    gScene.setTouchCalAvailable(true);  // Settings > Touch: its touch layer is a little off its picture
#endif
    sleepInit();
    ESP_ERROR_CHECK(board_init());
#if CONFIG_SQUATCH_BOARD_AMOLED_175
    {
        float v[4];
        if (storage::loadTouchCal(v)) {
            const board_touch_cal_t c = {v[0], v[1], v[2], v[3]};
            board_touch_cal_set(&c);
        }
    }
#endif
    gHavePower = power::init(board_i2c(), kChargeMa, kTrickleMa);
    if (gHavePower) power::keyInit();
    audio::init(board_i2c(), kAudioRail && gHavePower);
    radio::begin();
    ota::begin();
    if (cloud::enabled()) {
        char code[24];
        cloud::code(code, sizeof code);
        gScene.setBackupCode(code);
    }
    storage::Location here;
    const bool haveTown = storage::loadLocation(here);
    walltime::init(board_i2c(), haveTown && here.zone[0] ? here.zone : CONFIG_SQUATCH_TZ);
    {
        char ssid[33], pass[65];
        const bool have = storage::wifiCredentials(ssid, sizeof ssid, pass, sizeof pass);
        if (have) walltime::syncFromNetwork(ssid, pass);
        gScene.setWifiAvailable(kHotspotName);
        gScene.setFactoryResetAvailable(true);
        gScene.setWifiStatus(have ? Scene::WifiStatus::Saved : Scene::WifiStatus::NotSet, ssid);
        if (haveTown) gScene.setWifiTown(here.name);
        // Straight out of the box: a welcome with a QR code for setting up from a phone.
        if (!have && !storage::welcomed()) gScene.openWelcome();
    }
    weatherfetch::start();
    cloud::startPingChecks();  // "find me": about hourly, if a backups address is set

    startPet();
    xTaskCreatePinnedToCore(gameLoop, "game", 8192, nullptr, 5, nullptr, 1);
}
