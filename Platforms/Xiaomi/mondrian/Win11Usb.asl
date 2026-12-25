// SPDX-License-Identifier: BSD-2-Clause-Patent
DefinitionBlock ("", "SSDT", 2, "QCOMM ", "K60USB", 1)
{
    Scope (\_SB)
    {
        Device (USB0)
        {
            // Local board ID. Bind inbox USBXHCI through the standard CID.
            Name (_HID, "K60X0001")
            Name (_CID, "PNP0D10")
            Name (_STA, 0x0F)
            Name (_UID, Zero)
            Name (_CCA, Zero)
            // No wake claim until remote wake has been validated.
            Name (_CRS, ResourceTemplate ()
            {
                // DWC3 xHCI subwindow. GSI 165 is SPI 133 plus 32.
                Memory32Fixed (ReadWrite, 0x0A600000, 0x00008000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Shared) { 165 }
            })
        }
    }
}
