#pragma once

// Server and PC requests share this non-blocking gate so only one network task
// owns the Wi-Fi client stack at a time.
bool tryAcquireNetworkRequestGate();
void releaseNetworkRequestGate();
