// SPDX-License-Identifier: BSD-2-Clause-Patent
DefinitionBlock ("", "SSDT", 2, "QCOMM ", "K60USB", 1)
{
    Scope (\_SB)
    {
        Device (USB0)
        {
            Name (_HID, "PNP0D10")
            Name (_UID, Zero)
            Name (_CCA, Zero)
            // The test profile leaves the controller powered in S0.
            Name (_S0W, Zero)
            Name (_CRS, ResourceTemplate ()
            {
                // DWC3 xHCI subwindow. GSI 165 is SPI 133 plus 32.
                Memory32Fixed (ReadWrite, 0x0A600000, 0x00008000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Shared) { 165 }
            })
        }
    }
}
