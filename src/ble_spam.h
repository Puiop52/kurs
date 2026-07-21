#ifndef BLE_SPAM_H
#define BLE_SPAM_H

// "BLE Spam" -> pick a target OS (iOS/Android/Windows/Samsung); there is no
// per-device picker - once an OS is chosen, it continuously cycles random
// payloads (and a random BLE MAC each burst) on its own until you back out.
void bleSpamMenu();
void bleSpamStop();

#endif
