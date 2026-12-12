// Joining the configured Wi-Fi network for a moment: the clock sync and the weather each
// take the radio, join, do their one job over the network, and leave again.
#pragma once

namespace netjoin {

// Starts Wi-Fi and joins ssid; waits up to 30 s for an address. Call with the radio taken
// (radio::take()). Whether it worked or not, call leave() afterwards.
bool join(const char* ssid, const char* password);
// Why the last join() failed, as far as the router said: for the Wi-Fi page.
enum class Why {
    None,       // it worked, or nothing has been tried
    NotFound,   // no network of that name in range (or not on 2.4 GHz)
    Password,   // found, but the sign-in failed the way a wrong password does
    NoAnswer,   // found, but the router didn't answer or turned it away before the password was checked
    Weak,       // joined, then lost: the signal is too weak
    NoAddress,  // joined, but the router gave no address
    Other,
};
Why why();
// The Wi-Fi driver's own number for it (wifi_err_reason_t; 0 if none), to show beside the words.
int whyCode();
// Wi-Fi off again. Then radio::give().
void leave();

}  // namespace netjoin
