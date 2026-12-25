// SPDX-License-Identifier: BSD-2-Clause-Patent
// Dedicated K60 miniport. No compatible ID, generic storage class or
// child PDO that would offer another driver the raw UFS logical units.
DefinitionBlock ("", "SSDT", 2, "QCOMM ", "K60UFS01", 1)
{
    Scope (\_SB)
    {
        Device (UFS0)
        {
            Name (_HID, "K60U0001")
            Name (_UID, Zero)
            Name (_CCA, Zero)
            Name (_STA, 0x0F)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x01D84000, 0x00015000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 0x129 }
            })
        }
    }
}
