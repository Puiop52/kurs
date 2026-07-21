#ifndef FS_MANAGER_H
#define FS_MANAGER_H

// Mounts the flash filesystem (default "spiffs" partition, LittleFS driver).
// Call once from setup(); safe to call fileManagerMenu() even if this failed
// (it just shows an error instead of a file list).
void initFS();

void fileManagerMenu();

#endif
