// The forest clearing: draws the pet and turns gestures into care actions.
//
// Hardware-free like the sim: touch events and a millisecond clock come in, pixels go
// out to a Canvas. The scene never advances the sim; the front end calls Sim::tick()
// with real time, and the scene only reads the state and calls actions.
//
// Screen layout (480x480): status strip on top, the clearing, and a care tray that
// slides up from the bottom. Every touch target is at least 64 px.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "squatch/canvas.hpp"
#include "squatch/gesture.hpp"
#include "squatch/sim.hpp"
#include "squatch/sounds.hpp"
#include "squatch/weather.hpp"

namespace squatch {

class Scene {
public:
    static constexpr int kSize = 480;
    static constexpr int kStripTouchH = 64;  // the strip is drawn 40 px tall but touched at 64
    static constexpr int kTrayH = 116;

    struct Rect {
        int x, y, w, h;
        bool contains(int px, int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
        int cx() const { return x + w / 2; }
        int cy() const { return y + h / 2; }
    };

    enum class Overlay : uint8_t { None, Stats, Gallery, Trails, Settings, Name, Game, StartOver, Wifi, Touch };

    // Things you can pick up from the tray and give to Squatch.
    enum class Item : uint8_t { None, Berries, Fish, Roots, Brush, Poultice, Pinecone };

    // Tray buttons. The main page holds six; Feed opens the food page and More opens
    // Photos, Trails, the boarding stable and Settings.
    enum class Slot : uint8_t {
        Feed, Clean, Medicine, Play, Light, More, Back, Berries, Fish, Roots, Photos, Trails, Settings, Stable
    };

    // The device's settings. They belong to the toy, not the pet, so they aren't in the
    // pet's save: the front end keeps them (flash on the board, a file on the PC).
    struct Settings {
        uint8_t brightness = 3;  // a step of brightnessPercent(): 20, 40, 60, 80, 100%
        uint8_t timeout = 2;     // a step of screenTimeoutMs(): 15 s, 30 s, 1, 2, 5, 10 min, never
        uint8_t volume = 1;      // off, quiet (the default), medium, loud (Synth's steps)
        uint8_t rudolph = 0;     // the horse's red nose at Christmas: boop it to switch
    };
    static constexpr int kBrightnessSteps = 5;
    static constexpr int kTimeoutSteps = 7;
    static constexpr int kVolumeSteps = Synth::kVolumeSteps;
    static constexpr int kSettingRows = 3;  // brightness, screen timeout, volume

    explicit Scene(Sim& sim);

    void touch(const TouchEvent& e);
    void update(uint32_t nowMs);  // animation, long presses, and the sim's events
    void draw(Canvas& c);

    // True once after anything that changed the pet, so the front end saves promptly.
    bool takeSaveRequest();
    // True once when the trail map wants a fresh Wi-Fi scan. The front end scans (or
    // pretends to, on the PC) and passes the results to Sim::scoutTrails().
    bool takeScanRequest();

    // The device's battery, from the front end (the board's power chip). percent < 0
    // means there's no battery to show (the PC, or none connected).
    void setBattery(int percent, bool charging);
    int batteryPercent() const { return batteryPct_; }

    // The weather outside, from the front end (Open-Meteo on the board). A change of sky
    // gets a message, and the clearing shows it: clouds, fog, rain, snow, storms.
    void setWeather(const Weather& w);
    const Weather& weather() const { return weather_; }
    void setFahrenheit(bool on) { fahrenheit_ = on; }

    // ---- the games, from the tray's Play button: a picker, then one of three games, or a
    // quick game of catch with no timing at all. Each ends in Sim::finishedGame().
    enum class Game : uint8_t { None, Pick, Seek, Berry, Photo, Groom };
    static constexpr int kGameChoices = 4;  // Hide and Seek, Berry Catch, Blurry Photo, Quick Catch
    // The horse edition has five: Hide and Seek, Apple Catch, Grooming, Blurry Photo, Quick Catch.
    int gameChoiceCount() const { return species_ == Species::Horse ? 5 : kGameChoices; }
    // Grooming: brush off the mud, pick out the hooves, comb the mane, choose a ribbon. No clock.
    enum class GroomStep : uint8_t { Brush, Hooves, Mane, Ribbon };
    static constexpr int kMudSpots = 6, kTangles = 4, kRibbons = 4, kPebbles = 2;
    GroomStep groomStep() const { return groomStep_; }
    bool groomSpot(int i, float& x, float& y) const;  // a mud spot (Brush) or tangle (Mane) still there
    Rect pebbleArea(int i) const;                      // Hooves: the stones in the hoof in the close-up
    Rect ribbonArea(int i) const;
    static constexpr int kSeekSpots = 5;
    static constexpr int kBerriesToWin = 10;
    Game game() const { return game_; }
    bool gameOver() const { return gameOver_; }
    bool gameWon() const { return gameWon_; }
    int gameScore() const { return score_; }
    Rect gameChoiceArea(int i) const;
    Rect gameQuitArea() const;
    Rect seekSpotArea(int i) const;
    int seekAnswer() const { return seekSpot_; }
    Rect snapArea() const;
    bool petInFrame() const;  // Blurry Photo: inside the viewfinder right now
    float basketX() const { return basketX_; }

    // ---- the seasons, from the local date: autumn leaves (late September to November), and
    // for Halloween (October 15-31) a jack-o'-lantern to tap, bats at dusk, a harvest moon,
    // and a witch's hat for the last week.
    bool autumn() const;
    bool halloween() const;
    // Holiday decorations, by the local date: each stands where the jack-o'-lantern does, and
    // a tap on it does something. Halloween is the pumpkin; the rest are drawn each frame.
    enum class Holiday : uint8_t { None, Halloween, Thanksgiving, Christmas, Valentine, StPatrick, Easter, July4 };
    Holiday holiday() const;
    bool fireworksNight() const;  // New Year's Eve and Day, and the 4th of July, after dark
    bool hatWeek() const;
    Rect pumpkinArea() const;
    // Where the holiday decoration stands: by the right edge, or on a round screen far enough in
    // that the circle doesn't cut it off (and clear of the tray's handle).
    float decoX() const { return round_ ? 356.0f : 448.0f; }
    float decoY() const { return round_ ? 394.0f : 392.0f; }
    // Visitors: now and then an animal drops by for a while: a bunny, a bird, a deer at dawn
    // or dusk, a duck (with ducklings in spring), a butterfly in the warm months, an owl at
    // night. Tap one and it hurries off. Only while the screen is on, never in the way.
    // The horse edition's farm also gets visits from a hen (and her chicks), a goat, a sheep (a
    // lamb with her in spring), the farm dog, a piglet and the barn cat.
    enum class Visitor : uint8_t { None, Bunny, Bird, Deer, Duck, Butterfly, Owl, Hen, Goat, Sheep, Dog, Piglet, Cat };
    Visitor visitor() const { return visitor_; }
    Rect visitorArea() const;
    void previewVisitor(Visitor v);  // for tests and previews: this one, now
    void previewDate(int month, int day);  // for trying the seasons out; 0 goes back to the real date

    // ---- settings and the screen timeout
    void setSettings(const Settings& s);  // e.g. as loaded at start-up; out-of-range steps are clamped
    const Settings& settings() const { return settings_; }
    bool takeSettingsChanged();           // true once after the player changes one
    int brightnessPercent() const;
    uint32_t screenTimeoutMs() const;     // 0: never
    int volume() const { return findingMe() && !findMeQuiet_ ? 3 : settings_.volume; }  // 0 (off) .. kVolumeSteps - 1; loud when found
    // After the timeout with no touch the screen should go dark; the front end turns the
    // panel off and stops drawing. The touch that wakes it does nothing else, so a tap on
    // a dark screen can't feed or scold by accident. News (hatching, a knock at the door,
    // getting sick, low battery...) wakes it too.
    bool screenOff() const { return screenOff_; }
    // "Find me": someone pinged the toy (from the web page) because it's lost. It wakes, calls out
    // loudly every few seconds and flashes "HERE I AM!" until it's touched or durationMs pass.
    void startFindMe(uint32_t durationMs = 5 * 60 * 1000);
    bool findingMe() const { return findMeUntil_ != 0; }
    // Almost out of battery (5% or less, not charging): it calls "CHARGE ME!" for a minute, and again
    // every 20 minutes, so someone hears it and plugs it in before it goes dark. Loud by day; between
    // 9 pm and 7 am it only lights up, without a sound. Plugging in or a touch stops it.
    static constexpr int kChargeCallPercent = 5;
    bool callingForCharge() const { return findingMe() && chargeCall_; }
    void wake();
    void screenOffNow();  // e.g. the board's power key
    // Sounds to play, oldest first; the front end hands them to a Synth at volume(). Nothing
    // is queued with the volume off, or while the screen is off (except a knock: it wants you).
    bool takeCue(Cue& out);
    // How high to play a cue: the pet's own voice (its whinny, nicker, munching...) is
    // higher the younger it is; everything else plays as made. Pass it to Synth::play.
    float voicePitch(Cue c) const;

    // Naming: a big-letter keyboard that opens after hatching (or for any pet without a name),
    // and from the stats page by tapping the name. Keys 0..25 are A..Z, 26 a space, 27 delete.
    static constexpr int kNameKeys = 28;
    static constexpr int kMaxNameLen = 10;
    Rect nameKeyArea(int i) const;
    Rect nameSuggestArea() const;
    Rect nameDoneArea() const;
    Rect nameEditArea() const;  // on the stats page
    const char* nameDraft() const { return nameDraft_; }

    // The settings page: row 0 brightness, 1 screen timeout, 2 volume, each with - and +.
    Rect settingButtonArea(int row, bool plus) const;
    Rect settingsDoneArea() const;
    // Start over: a button on the settings page, then a page to confirm: a new egg keeping the
    // photos, footprints and trail map, a new egg with nothing kept, or cancel.
    Rect startOverArea() const;
    Rect startKeepArea() const;
    Rect startWipeArea() const;
    Rect startCancelArea() const;
    // Boards: a fourth choice, "like new", which (after a second tap to confirm) asks the board to
    // erase everything, Wi-Fi and settings too, and restart as out of the box.
    void setFactoryResetAvailable(bool on) { factoryAvailable_ = on; }
    Rect startNewArea() const;  // {0,0,0,0} when not offered
    bool takeFactoryReset() {
        const bool r = factoryReset_;
        factoryReset_ = false;
        return r;
    }

    // ---- layout queries, for the tests and the front end
    Rect squatchArea() const;  // where tapping or dropping reaches the pet (or egg)
    Rect stumpArea() const;    // where food is left out while it's away
    Rect messArea(int i) const;
    Rect handleArea() const;   // the tray's pull tab
    Rect homeArea() const;     // BRING HOME, while it's at the boarding stable
    Rect footprintArea() const;
    // The trail map: one row per trail, and the button that scans again.
    Rect trailRowArea(int i) const;
    Rect rescanArea() const;
    Rect trailsDoneArea() const;
    bool scanning() const { return scanning_; }
    const char* trailNote() const { return trailNote_; }  // the map's status line
    int slotCount() const;
    Rect slotArea(int i) const;
    Slot slotAt(int i) const;
    bool trayOpen() const { return trayTarget_ > 0.5f; }
    Item held() const { return held_; }
    Overlay overlay() const { return overlay_; }
    void closeOverlays() {  // back to the paddock (for tests and screenshots)
        overlay_ = Overlay::None;
        petOverride_ = false;
        trayTarget_ = 0;
    }
    const char* toast() const;  // the message showing now, or nullptr

    // The scenery (sky, ground, trees, stump, lantern) changes only with the time of day, so
    // it's drawn once a minute into a buffer of its own and copied in each frame. Off draws
    // it all every frame (for tests that compare the two).
    void setSceneryCache(bool on) { cacheScenery_ = on; sceneryKey_ = -1; }

    // Extra detail for screens with pixels and speed to spare (the phone): fur texture and
    // shading on the pet, layered pines, grass, stones and flowers. The boards leave it off.
    // Which animal lives here. The game is the same; the horse edition draws a foal that
    // grows into a horse (a rare one is a unicorn) instead of a Squatch.
    enum class Species : uint8_t { Squatch, Horse };
    void setSpecies(Species s) {
        species_ = s;
        sceneryKey_ = -1;
    }
    Species species() const { return species_; }

    void setDetail(bool on) {
        detail_ = on;
        sceneryKey_ = -1;
    }
    bool detail() const { return detail_; }

    // ---- Wi-Fi setup (boards only): Settings gets a Wi-Fi button and page. The board tells
    // the page what's saved and how setup is going; the page asks the board to start or stop
    // its setup hotspot. Hardware-free: the board does the radio work.
    enum class WifiStatus : uint8_t { NotSet, Saved, Joined, SetupRunning, Checking, Failed };
    void setWifiAvailable(const char* hotspotName);  // the board can do it; its setup hotspot's name
    void setWifiStatus(WifiStatus st, const char* ssid);
    // With Failed: why, as far as the router said, so the page can say what to try. code is the
    // Wi-Fi driver's own number, shown small beside "COULDN'T JOIN" (0 hides it).
    enum class WifiFail : uint8_t { Unknown, NotFound, Password, NoAnswer, Weak, NoAddress, Other };
    void setWifiFail(WifiFail why, int code) {
        wifiFail_ = why;
        wifiFailCode_ = code;
    }
    const char* wifiFailAdvice() const;
    void setWifiTown(const char* name);  // shown under the network: where the weather and clock are for
    // 1: start the setup hotspot, 2: stop it; 0 nothing. Once per press.
    int takeWifiRequest();
    Rect wifiButtonArea() const;  // on the settings page
    // Updates over the air, shown on the Wi-Fi page with the build number; tapping that row
    // asks for a check (takeWifiRequest() == 3). Unavailable hides it (the PC, the phone).
    enum class UpdateStatus : uint8_t { Unavailable, Idle, Checking, UpToDate, Downloading, Failed, Restarting };
    void setUpdateStatus(UpdateStatus st, int build, int percent);
    // Cloud backups: this board's backup code, shown on the Wi-Fi page ("" hides it).
    void setBackupCode(const char* code);
    // First start: the Wi-Fi page opens as a welcome and asks for the setup hotspot
    // (takeWifiRequest() == 1). While it's up the page shows a QR code a phone camera scans to
    // join it; the phone then opens the setup page, which also has the guide.
    void openWelcome();
    bool welcoming() const { return welcome_; }
    // While the hotspot is up: a phone has joined it. Its setup page should open by itself; the
    // screen then shows a second code, for the page's address, in case it doesn't.
    void setSetupPhoneJoined(bool on) { setupPhone_ = on; }
    // True once, when the welcome is done with: Wi-Fi joined, or put off with LATER.
    bool takeWelcomeDone() {
        const bool d = welcomeDone_;
        welcomeDone_ = false;
        return d;
    }
    Rect updateArea() const;
    Rect wifiSetupArea() const;   // on the Wi-Fi page: Set up / Cancel
    Rect wifiDoneArea() const;

    // Things to do in the clearing, and what it says. All just for fun: none of them is
    // needed to raise it, and none needs quick fingers.
    Rect treeArea(int i) const;  // 0 left, 1 right: tap to shake it (a pinecone may fall)
    Rect fireArea() const;       // tap to light the campfire for a while (the horse: its water trough)
    bool drinking() const;       // the horse is off to the trough for a drink
    Rect coneArea() const;       // a pinecone on the ground: tap to toss it, or flick it
    bool coneOnGround() const { return fetch_ == Fetch::Lying; }
    bool fetching() const { return fetch_ == Fetch::Chase || fetch_ == Fetch::Carry; }
    bool fireLit() const;
    const char* bubble() const;  // what it's saying, or nullptr

    // Just the clearing and the pet: no status strip, tray or messages, and no naming page.
    // For the watch, which draws its own controls on top.
    // Bigger lettering for small screens (the 1.8" AMOLED shows this 480x480 scene at 368x368):
    // text one size up, with longer lines wrapped or reworded to fit.
    // The trail map needs Wi-Fi scans, which the store edition of the phone app does without
    // (Android counts them as location): off, More has no TRAILS button.
    void setTrailsAvailable(bool on) { trailsAvailable_ = on; }
    // The store edition must link to its privacy policy from inside the app: a PRIVACY button on
    // the settings page (where the boards have WI-FI). True once per press; the app opens the page.
    void setPrivacyAvailable(bool on) { privacyAvailable_ = on; }
    bool takePrivacyRequest() {
        const bool r = privacyRequest_;
        privacyRequest_ = false;
        return r;
    }
    Rect privacyArea() const;
    // Touch calibration, for a board whose touch layer doesn't sit quite on its picture (the round
    // 1.75C): a TOUCH button on the settings page opens a page where a dot shows where each tap
    // landed. FIX IT shows kTouchTargets targets one at a time; from the taps on them comes a
    // correction, in scene px as the page is shown: where a touch really was = a * reported + b,
    // on each axis. The scale is only used when it's clearly off (kTouchScaleMin), since five taps
    // can't measure a small one; otherwise a = 1 and b is the average miss. The board takes it
    // (true once per fit), applies it to its touch readings and keeps it. RESET asks the board to
    // go back to its built-in numbers (true once per press).
    struct TouchFit {
        float ax = 1, bx = 0, ay = 1, by = 0;
    };
    static constexpr int kTouchTargets = 5;
    static constexpr int kTouchReach = 90;           // a tap further than this from the target doesn't count
    static constexpr float kTouchScaleMin = 0.06f;   // a scale closer to 1 than this is taken as 1
    static constexpr float kTouchScaleMax = 0.15f;   // and one further off is not believed
    void setTouchCalAvailable(bool on) { touchAvailable_ = on; }
    bool takeTouchFit(TouchFit& out) {
        const bool r = touchFitReady_;
        touchFitReady_ = false;
        if (r) out = touchFit_;
        return r;
    }
    bool takeTouchReset() {
        const bool r = touchReset_;
        touchReset_ = false;
        return r;
    }
    Rect touchButtonArea() const;  // on the settings page; {0,0,0,0} when not offered
    Rect touchFixArea() const;     // on the touch page: FIX IT, RESET, DONE
    Rect touchResetArea() const;
    Rect touchDoneArea() const;
    int touchStep() const { return touchStep_; }  // 0: the page; 1..kTouchTargets: that target is up
    static void touchTarget(int step, int& x, int& y);  // where target 1..kTouchTargets is
    // Touch slop for a small screen (see GestureReader::setSlop).
    void setTouchSlop(int px) { gestures_.setSlop(px); }
    // The owner's first name (from the board's setup page; never in the save or the backups): the pet
    // greets them by it now and then. Letters, spaces, - and ' only, up to kMaxOwnerLen; "" for none.
    static constexpr int kMaxOwnerLen = 10;
    void setOwnerName(const char* name);
    const char* ownerName() const { return owner_; }
    void setBigText(bool on) {
        bigText_ = on;
        sceneryKey_ = -1;
    }
    // A round screen (the 1.75C). The paddock and the tray fill the whole circle: only a circle of
    // kRoundRFull scene px around the middle is seen. While a page (an overlay) is open the board
    // shows the scene a little smaller, so a circle of kRoundRPage is seen and the pages' corners
    // keep their buttons. Either way the top bar, the tray and every button keep inside roundR().
    static constexpr float kRoundRFull = 240, kRoundRPage = 278;
    bool roundZoomedOut() const { return round_ && overlay_ != Overlay::None; }
    float roundR() const { return roundZoomedOut() ? kRoundRPage : kRoundRFull; }
    // How far down a touch counts as on the top bar (lower on the round screen's full view).
    int stripTouchH() const { return round_ && !roundZoomedOut() ? 124 : kStripTouchH; }
    void setRound(bool on) { round_ = on; }
    bool round() const { return round_; }
    bool insideRound(const Rect& r, float margin = 0) const;  // every corner within the circle
    Rect fitRound(Rect r) const;  // on a round screen: nudged toward the middle and narrowed till it fits
  private:
    Rect settingsDoneAreaRaw() const;
    Rect startOverAreaRaw() const;
    Rect privacyAreaRaw() const;
    Rect wifiButtonAreaRaw() const;
    Rect wifiSetupAreaRaw() const;
    Rect wifiDoneAreaRaw() const;
    Rect startCancelAreaRaw() const;
    Rect nameEditAreaRaw() const;
    Rect nameSuggestAreaRaw() const;
    Rect nameDoneAreaRaw() const;
    Rect rescanAreaRaw() const;
    Rect trailsDoneAreaRaw() const;
    Rect footprintAreaRaw() const;
    Rect gameQuitAreaRaw() const;
    Rect updateAreaRaw() const;
  public:
    int trayH() const { return round_ ? 227 : kTrayH; }
    bool bigText() const { return bigText_; }

    void setCompact(bool on) {
        compact_ = on;
        if (on) askedName_ = true;
    }

private:
    enum class React : uint8_t { None, Flinch, Peek, Wave, Happy, Eat, Shake, Sneeze, Wobble, Sulk, Boop, Giggle, Pat, Swat };
    enum class DragMode : uint8_t { None, Item, Stroke, Toss };
    enum class ParticleKind : uint8_t { Heart, Sparkle, Crumb, Zzz, Pinecone, Drop, Shell, PlusOne, Ring, Leaf, Ember };
    // A pinecone to play fetch with: lying in the grass, in the air, chased, or carried back.
    enum class Fetch : uint8_t { None, Lying, Flying, Chase, Carry };

    struct Particle {
        ParticleKind kind;
        float x, y, vx, vy;
        uint32_t born, life;
    };

    struct Toast {
        char text[40];
    };

    struct Look;  // a pose for drawSquatch

    // ---- input
    void handle(const Gesture& g);
    void onTap(int x, int y);
    void onDragStart(const Gesture& g);
    void onDragMove(const Gesture& g);
    void onDragEnd(const Gesture& g);
    void pressSlot(Slot s);
    bool useItem(Item it, int x, int y);  // false when nothing there takes it

    // ---- actions, with feedback
    void doFeed(Food f);
    void doClean(float x, float y);
    void doBrush();
    void doMedicine();
    void doPlay();
    void doPet();
    void doScold();
    void doAnswerCall();
    void doLeaveFood();
    void doForage(int trail);
    void openTrails();
    void changeSetting(int row, int by);
    void openNaming();
    void suggestName();
    void cue(Cue c);
    void requestScan();
    void note(const char* text);
    void tapPet();
    void petMare();  // before the birth: the mother answers a touch
    uint32_t lastMarePat_ = 0;
    int mareTurn_ = 0;
    void touchPet(int x, int y);  // a tap on a friendly pet: nose, belly or head
    void shakeTree(int i);
    void tossCone(float vx, float vy, float vz);
    void lightFire();
    void updateFetch(float dt);
    bool appleEaten_ = false;  // the horse ate the apple it went for, and is wandering back
    uint32_t eatUntil_ = 0;
    void endFetch();
    bool canPlay() const;
    void drawCone(Canvas& c);
    float treeSway(float treeX) const;
    // ---- talking
    void speak(const char* text, uint32_t ms = 2400);
    void greet();
    void chatter();
    void drawBubble(Canvas& c);
    void sayNotNow();
    void saved(Result r);

    // ---- animation
    void handleEvent(const Event& e);
    void react(React r, uint32_t ms);
    void say(const char* text, bool now = false);  // now: replace whatever is showing
    void spawn(ParticleKind k, float x, float y, float vx, float vy, uint32_t life);
    void animate(float dt);
    float rand01();

    // ---- where things are
    bool hatched() const;
    bool hiding() const;
    float squatchScale() const;
    float squatchX() const;
    float squatchFoot() const;
    float headY() const;
    float trayTop() const;
    float hourOfDay() const;
    float darkness() const;  // 0 day .. 1 night
    int visibleMesses() const;
    bool foodLeftToday() const;
    void furColours(Rgb& fur, Rgb& face, Rgb& mark) const;
    // A horse's coat, mane and tail, and its markings; unicorn says whether it has a horn.
    void horseColours(Rgb& coat, Rgb& mane, Rgb& muzzle, bool& unicorn, bool& golden) const;
    void drawHorse(Canvas& c, const Look& look, bool mother = false);
    void drawHidingHorse(Canvas& c);
    void drawMare(Canvas& c);
    bool newborn() const;
    const char* stageName(Stage st) const;     // the horse edition says FOAL, YEARLING...
    const char* formName(AdultForm f) const;
    void horseCoatName(char* out, size_t n) const;  // the horse edition's 'egg': its mother, waiting for the foal
    void drawFence(Canvas& c);
    void drawAppleTree(Canvas& c, float x, float base);
    void drawBarn(Canvas& c);
    void drawHayBale(Canvas& c);
    void drawTrough(Canvas& c);

    // ---- drawing
    Rgb sh(Rgb c) const;  // shade a scenery colour for the time of day
    void drawScenery(Canvas& c);  // everything that only changes with the time of day
    void drawSky(Canvas& c);
    void drawStars(Canvas& c);
    void drawClouds(Canvas& c);
    void drawPumpkin(Canvas& c, bool lit);
    void drawBats(Canvas& c);
    void drawFallenLeaves(Canvas& c);
    void drawFallingLeaves(Canvas& c);
    void localDate(int& month, int& day) const;
    int localYear() const;
    void tapPumpkin();
    void tapDecoration();
    void drawDecoration(Canvas& c);  // the holidays other than Halloween
    void drawFireworks(Canvas& c);
    void openGames();
    void startGame(Game g);
    void gameTap(int x, int y);
    void updateGame();
    void finishGame(bool won, const char* msg);
    void endGame(bool reward);
    void drawGame(Canvas& c);
    void drawGamePicker(Canvas& c);
    void drawBush(Canvas& c, float x, float y);
    void drawPeek(Canvas& c, float x, float y);
    void drawFog(Canvas& c);
    void drawSnowCover(Canvas& c);
    void drawPrecipitation(Canvas& c);
    float overcast() const;  // 0 clear .. 1 a dark storm sky
    void drawGround(Canvas& c);
    void drawTree(Canvas& c, float x, float base, float size);
    void drawStump(Canvas& c);
    void drawGroundDetail(Canvas& c);
    void drawTreeDetail(Canvas& c, float x, float base, float size);
    void drawFur(Canvas& c, float cx, float cy, float rx, float ry, Rgb fur, float s, int n, uint32_t seed, bool radial);
    void drawFringe(Canvas& c, float cx, float cy, float rx, float ry, Rgb lit, Rgb shade, float s, int n, float from, float to);
    void drawCampfire(Canvas& c, bool flames);
    void drawLantern(Canvas& c);
    void drawEgg(Canvas& c);
    void drawPet(Canvas& c);
    void drawSquatch(Canvas& c, const Look& look);
    void drawHidingHead(Canvas& c);
    void drawHidingEyes(Canvas& c);
    void drawAwayTrail(Canvas& c);
    void drawParticles(Canvas& c);
    void drawStrip(Canvas& c);
    void drawBattery(Canvas& c, float x, float y);
    void drawToast(Canvas& c);
    void drawTray(Canvas& c);
    void drawItem(Canvas& c, Item it, float x, float y, float size);
    void drawSlotIcon(Canvas& c, Slot s, float x, float y);
    void drawStats(Canvas& c);
    void drawGallery(Canvas& c);
    void drawTrails(Canvas& c);
    void drawSettings(Canvas& c);
    void drawNaming(Canvas& c);
    void drawStartOver(Canvas& c);
    void startOver(bool keepCollection);
    void drawForagingBanner(Canvas& c);
    void drawBoarding(Canvas& c);
    void toggleBoarding();
    void drawLandmarkIcon(Canvas& c, LandmarkKind k, float x, float y, float size);

    Sim& sim_;
    GestureReader gestures_;

    uint32_t now_ = 0;
    bool started_ = false;
    double t_ = 0;  // animation seconds
    float dark_ = 0;  // darkness() for the frame being drawn
    uint32_t rng_ = 0x2545F491u;
    bool saveRequested_ = false;

    // tray
    float trayAnim_ = 0, trayTarget_ = 0;
    enum class Page : uint8_t { Main, Food, More };
    Page page_ = Page::Main;
    Item held_ = Item::None;
    DragMode drag_ = DragMode::None;
    float dragX_ = 0, dragY_ = 0;
    float strokeLen_ = 0;
    bool strokeDone_ = false, swipeCleaned_ = false;

    Overlay overlay_ = Overlay::None;

    // the trail map
    bool scanRequested_ = false, scanning_ = false;
    uint32_t scanSince_ = 0, lastScanMs_ = 0;
    bool everScanned_ = false;
    char trailNote_[40] = {};

    char nameDraft_[kMaxNameLen + 1] = {};
    uint32_t askNameAt_ = 0;   // when to open the naming page for a pet with no name
    bool askedName_ = false;
    uint8_t suggestion_ = 0;
    std::vector<uint16_t> scenery_;
    int sceneryKey_ = -1;
    bool cacheScenery_ = true;
    bool compact_ = false;
    bool bigText_ = false;
    bool trailsAvailable_ = true;
    bool privacyAvailable_ = false, privacyRequest_ = false;
    bool touchAvailable_ = false, touchFitReady_ = false, touchReset_ = false;
    TouchFit touchFit_;
    int touchStep_ = 0, touchMisses_ = 0;
    int16_t touchTapX_[kTouchTargets] = {}, touchTapY_[kTouchTargets] = {};
    int touchDotX_ = -1, touchDotY_ = 0;  // the last tap on the touch page, to show
    enum class TouchNote : uint8_t { None, Fixed, Reset, GaveUp };
    TouchNote touchNote_ = TouchNote::None;
    void touchPageTap(int x, int y);
    void finishTouchFit();
    void drawTouch(Canvas& c);
    bool fourSettingButtons() const { return touchAvailable_ && (wifiAvailable_ || privacyAvailable_); }
    bool welcome_ = false, welcomeDone_ = false;
    uint32_t findMeUntil_ = 0, findMeNextCall_ = 0;
    bool chargeCall_ = false, findMeQuiet_ = false;
    uint32_t nextChargeCall_ = 0;
    void startChargeCall();
    void updateChargeCall();
    void drawFindMe(Canvas& c) const;
    bool factoryAvailable_ = false, confirmNew_ = false, factoryReset_ = false;
    uint8_t qr_[160] = {};  // the setup hotspot as a Wi-Fi QR code (qrcodegen's format), if qrSize_ > 0
    int qrSize_ = 0;
    uint8_t qrUrl_[160] = {};  // the setup page's address, for once a phone has joined
    int qrUrlSize_ = 0;
    bool setupPhone_ = false;
    void drawQr(Canvas& c, float cx, float y, int modulePx) const;
    bool welcomeLater() const { return welcome_ && wifiStatus_ != WifiStatus::Joined && wifiStatus_ != WifiStatus::Saved; }
    // The text size to draw at: one up with big text (titles, 3 and over, stay).
    int ts(int scale) const { return bigText_ && scale <= 2 ? scale + 1 : scale; }
    // Text centred on cx from y down, wrapped at spaces to maxW at ts(scale); returns the y
    // below it. lines() counts the lines it would take.
    float para(Canvas& c, float cx, float y, const char* text, int scale, Rgb col, float maxW, float a = 1) const;
    int lines(const char* text, int scale, float maxW) const;
    static float lineStep(int scaleDrawn) { return 9.0f * scaleDrawn + 2; }
    // A label centred in r at ts(scale): on two lines if it's too wide, smaller as a last resort.
    void label(Canvas& c, const Rect& r, const char* text, int scale, Rgb col, float a = 1) const;
    bool detail_ = false;
    Species species_ = Species::Squatch;
    float faceDir_ = 1;  // the horse faces right (1) or left (-1)
    float moveDir_ = 1;  // the way it last moved: it walks facing this way
public:
    float facing() const { return faceDir_; }
    bool walking() const { return walkAmt_ > 0.15f; }
    float movingDir() const { return moveDir_; }
private:
    Settings settings_;
    Cue cues_[8];
    bool cueBabble_[8] = {};  // that cue was only speech babble
    int cueCount_ = 0;
    uint32_t nextKnockSound_ = 0;
    Weather weather_;
    int previewMonth_ = 0, previewDay_ = 0;
    struct FallingBerry {
        float x, vy;
        uint32_t born;
        bool live;
    };
    Game game_ = Game::None;
    bool gameOver_ = false, gameWon_ = false, petOverride_ = false, running_ = false, snapped_ = false, runRight_ = true;
    int score_ = 0, tries_ = 0, seekSpot_ = 0, runsLeft_ = 0;
    uint8_t seekWrong_ = 0;  // a bit per spot already looked behind
    uint32_t gameUntil_ = 0, resultUntil_ = 0, nextEvent_ = 0, runStart_ = 0;
    float basketX_ = 240, gameX_ = 0;
    FallingBerry berries_[10]{};
    char gameMsg_[32] = {};
    int64_t greetedDay_ = -1;
    uint32_t giggleAt_ = 0;
    uint32_t fanUntil_ = 0;  // the turkey's tail, shown off
    bool fahrenheit_ = false;
    uint32_t nextLightning_ = 0, lightningUntil_ = 0;
    bool settingsChanged_ = false;
    bool screenOff_ = false, waking_ = false;
    uint32_t lastInputMs_ = 0;
    uint8_t fingers_ = 0;  // a bit for each finger down

    int batteryPct_ = -1;
    bool charging_ = false;
    bool warnedLowBattery_ = false;
    uint32_t nextGlint_ = 0;  // a Golden coat's sparkle

    // pet animation
    React react_ = React::None;
    uint32_t reactUntil_ = 0;
    uint32_t nextBlink_ = 1500, blinkUntil_ = 0;
    uint32_t nextIdle_ = 4000;  // next spontaneous wave, wobble or glance
    float lookX_ = 0, lookTarget_ = 0;
    float wanderX_ = 240, wanderTarget_ = 240, wanderV_ = 0;  // wanderV_: px/s, eased
    // The horse's legs follow how far it actually moves: a stride's phase and how much it's
    // walking (0 standing .. 1 walking), eased so it starts and stops smoothly.
    float gaitPhase_ = 0, walkAmt_ = 0, lastPetX_ = -1;
    uint32_t nextWander_ = 0;
    uint32_t nextZ_ = 0, nextThrow_ = 0, nextSneeze_ = 0, nextKnock_ = 0;
    uint32_t flashUntil_ = 0;
    float lookY_ = 0, lookTargetY_ = 0;
    float fingerX_ = 240, fingerY_ = 240;
    uint32_t fingerUntil_ = 0;  // its eyes follow a finger until then
    uint32_t pokeSince_ = 0;
    int pokes_ = 0, tickles_ = 0;

    // the clearing
    int shakingTree_ = -1, shakes_ = 0;
    uint32_t shakeUntil_ = 0;
    Fetch fetch_ = Fetch::None;
    float coneX_ = 0, coneY_ = 0, coneZ_ = 0, coneVx_ = 0, coneVy_ = 0, coneVz_ = 0;
    float fetchX_ = 240;  // where the pet is while it fetches
    uint32_t coneSince_ = 0;
    uint32_t fireUntil_ = 0, nextEmber_ = 0;
    uint32_t nextClop_ = 0;
    float stepPhase_ = 0;  // the gait phase at the last hoofstep check
    static constexpr int kStepsPerWalk = 4;            // hoofbeats heard as it sets off
    static constexpr uint32_t kStepQuietMs = 30000;    // then none for this long
    int stepsLeft_ = kStepsPerWalk;
    uint32_t stepQuietUntil_ = 0;
    int applesInRow_ = 0;  // apples fed one after another
    uint32_t tootAt_ = 0;  // ...and the consequence, due then
    uint32_t drinkAt_ = 0, nextSlurp_ = 0, barnPeekUntil_ = 0;
    uint8_t showNews_ = 0;  // the weekly show's result waiting to be told: ribbon + 1 (1: none this week)
    void tellShowNews();
    void drawRosette(Canvas& c, float x, float y, float r, int ribbon) const;
    float drinkFromX_ = 0;  // where it set off from (it walks back there)
    bool canDrink() const;
    Visitor visitor_ = Visitor::None;
    float visX_ = 0, visY_ = 0, visDir_ = 1, visV_ = 0, visStopX_ = 0;
    uint32_t visStopUntil_ = 0;  // farm visitors: where they stop a while, and till when
    uint32_t visSince_ = 0, nextVisit_ = 0, visNextCall_ = 0;
    bool visLeaving_ = false;
    void startVisitor(Visitor v);
    void updateVisitor(float dt);
    void tapVisitor();
    void drawVisitor(Canvas& c, bool behind);
    bool wifiAvailable_ = false;
    WifiStatus wifiStatus_ = WifiStatus::NotSet;
    WifiFail wifiFail_ = WifiFail::Unknown;
    int wifiFailCode_ = 0;
    UpdateStatus updateStatus_ = UpdateStatus::Unavailable;
    int updateBuild_ = 0, updatePercent_ = 0;
    char backupCode_[24] = {};
    bool updateShown() const;
    char wifiSsid_[33] = {}, wifiHotspot_[24] = {}, wifiTown_[40] = {};
    int wifiRequest_ = 0;
    void drawWifi(Canvas& c);
    void drawWifiBig(Canvas& c);
    void drawStartOverFour(Canvas& c);
    // Grooming
    GroomStep groomStep_ = GroomStep::Brush;
    float groomDirt_[kMudSpots] = {};       // 1 = mucky, 0 = clean: mud for Brush, tangles for Mane
    int hoof_ = 0;                          // which hoof, 0..3
    uint8_t pebbles_ = 0;                   // bits: stones still in this hoof
    float rubX_ = -1, rubY_ = -1;           // the finger's last place, for how far it has brushed
    uint32_t nextBrushCue_ = 0;
    // Where the groomed horse was last drawn, so the spots sit on it.
    float gBodyX_ = 0, gBodyY_ = 0, gBodyRx_ = 0, gBodyRy_ = 0, gLegX_ = 0, gLegY_ = 0;
    float gManeX_[kTangles] = {}, gManeY_[kTangles] = {}, gScale_ = 1;
    bool gDrawn_ = false;
    uint8_t ribbon_ = 0;                    // 1.. a ribbon in its mane, until ribbonUntil_
    uint32_t ribbonUntil_ = 0;
    void groomRub(float x, float y, float amount);
    void groomNext();
    void drawGroom(Canvas& c);
    void drawBow(Canvas& c, float x, float y, float s, int colour);
    void drawHorsePeek(Canvas& c, float x, float y, bool shaded);
    uint32_t bornAt_ = 0;  // when the foal arrived: its mother walks back to the barn after

    // talking
    char bubble_[28] = {};
    char owner_[kMaxOwnerLen + 1] = {};
    bool round_ = false;
    char named_[28] = {};  // a line with the owner's name in it, for speak()/say()
    // "<base>, NAME!" (or base alone without a name, or by chance when sometimes is set).
    const char* withName(const char* base, const char* end = "!", bool sometimes = true);
    uint32_t bubbleUntil_ = 0, nextChatter_ = 30000, greetAt_ = 1200, offAt_ = 0;
    bool greeted_ = false, wasOff_ = false;
    uint8_t lastChatter_ = 255;
    const char* recentLines_[8] = {};  // the horse's last few things said, so it doesn't repeat itself
    uint8_t recentAt_ = 0;
    void horseChatter();
    void sayFresh(const char* const* lines, int n);

    static constexpr size_t kMaxParticles = 48;
    Particle particles_[kMaxParticles]{};
    size_t particleCount_ = 0;

    static constexpr size_t kMaxToasts = 3;
    Toast toasts_[kMaxToasts]{};
    size_t toastCount_ = 0;
    uint32_t toastUntil_ = 0;
};

const char* toString(Scene::Slot s);

}  // namespace squatch
