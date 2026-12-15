// SPDX-License-Identifier: BSD-2-Clause-Patent
// Exclusive to the K60 flat PE. SM8450 TLMM base 0xf100000, stride 4 KiB.
// GPIO SPI, reset, IRQ (polled), AVDD and APSS DRV2 active-set pages.
// No GIC assignment for the GPIO, no serial engine DMA, no GPIO controller.
DefinitionBlock ("", "SSDT", 2, "QCOMM ", "K60TS001", 1)
{
    External (\_SB.K9OK, IntObj)
    Scope (\_SB)
    {
        Device (TSC0)
        {
            Name (_HID, "K60T9916")
            Name (_UID, Zero)
            Name (_CCA, Zero)
            Name (_STA, 0x0F)
            Name (_STR, Unicode ("Goodix GT9916 (Redmi K60)"))
            Name (FULL, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x0F110000, 0x6000)
                Memory32Fixed (ReadWrite, 0x0F147000, 0x1000)
                Memory32Fixed (ReadWrite, 0x17A20000, 0x2000)
            })
            Name (PINS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x0F110000, 0x6000)
                Memory32Fixed (ReadWrite, 0x0F147000, 0x1000)
            })
            Method (_CRS, 0, NotSerialized)
            {
                If (CondRefOf (\_SB.K9OK))
                {
                    If (LEqual (\_SB.K9OK, One)) { Return (PINS) }
                }
                Return (FULL)
            }
        }
    }
}
