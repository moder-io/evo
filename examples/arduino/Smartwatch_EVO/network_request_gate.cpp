#include "network_request_gate.h"

#include <Arduino.h>

namespace {
portMUX_TYPE gateMutex = portMUX_INITIALIZER_UNLOCKED;
bool gateBusy = false;
}

bool tryAcquireNetworkRequestGate() {
  portENTER_CRITICAL(&gateMutex);
  const bool acquired = !gateBusy;
  if (acquired) gateBusy = true;
  portEXIT_CRITICAL(&gateMutex);
  return acquired;
}

void releaseNetworkRequestGate() {
  portENTER_CRITICAL(&gateMutex);
  gateBusy = false;
  portEXIT_CRITICAL(&gateMutex);
}
