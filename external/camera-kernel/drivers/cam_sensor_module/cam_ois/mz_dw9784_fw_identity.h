#ifndef MZ_DW9784_FW_IDENTITY_H
#define MZ_DW9784_FW_IDENTITY_H

/*
 * Offline identity constants only.
 *
 * Confirmed from out/cold07-dw9784-download-open-camera-disasm.log
 * (dw9784_download_open_camera, region 0x165cf4..0x165d28):
 *
 *   0x165cf8  mov w11, #0x9784   ; chip sample id -> g_firmwareContext+0x00
 *   0x165cf4  mov w10, #0x0402   ; target firmware version -> g_firmwareContext+0x10
 *
 * The DW9784_FW pointer stored at g_firmwareContext+0x08 is factory-owned
 * (adrp/add @0x165cfc/0x165d00) and is intentionally NOT reproduced here.
 * No download, flash, force or generic hardware control is defined.
 */

#define MZ_DW9784_CHIP_SAMPLE_ID   0x9784u  /* chip sample id, g_firmwareContext+0x00 */
#define MZ_DW9784_FW_VERSION_KEY   0x0402u  /* fixed target fw version, g_firmwareContext+0x10 */

#endif /* MZ_DW9784_FW_IDENTITY_H */
