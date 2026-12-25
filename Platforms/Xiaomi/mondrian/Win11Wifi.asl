// SPDX-License-Identifier: BSD-2-Clause-Patent
// Reserve board resources only. Dynamic CFG0 is NOT a linear ECAM.
// No _PRT, MSI or DMA contract until a Windows host controller owns RC0.
DefinitionBlock ("", "SSDT", 2, "QCOMM ", "K60RC001", 1)
{
    Scope (\_SB)
    {
        Device (WRC0)
        {
            Name (_HID, EisaId ("PNP0C02"))
            Name (_UID, 0x6040)
            Name (_STA, 0x0F)
            Name (_CRS, ResourceTemplate () {
                Memory32Fixed (ReadWrite, 0x01C00000, 0x3000)
                Memory32Fixed (ReadWrite, 0x01C06000, 0x2000)
                Memory32Fixed (ReadWrite, 0x60000000, 0x2000)
                Memory32Fixed (ReadWrite, 0x60100000, 0x00100000)
                Memory32Fixed (ReadWrite, 0x60200000, 0x00100000)
                Memory32Fixed (ReadWrite, 0x60300000, 0x03D00000)
            })
        }
    }
}
