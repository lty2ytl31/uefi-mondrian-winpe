#ifndef _PLATFORM_BOOT_MANAGER_H_
#define _PLATFORM_BOOT_MANAGER_H_

EFI_STATUS
SetupKeypad (IN EFI_DEVICE_PATH_PROTOCOL *DevicePath);

EFI_STATUS
RegisterKeyCallback (IN EFI_DEVICE_PATH_PROTOCOL *DevicePath);

VOID
UnregisterKeyCallback ();

BOOLEAN
EnterBootManager ();

#endif /* _PLATFORM_BOOT_MANAGER_H_ */
