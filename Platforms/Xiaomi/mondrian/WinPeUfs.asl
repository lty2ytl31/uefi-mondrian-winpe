// SPDX-License-Identifier: BSD-2-Clause-Patent
DefinitionBlock ("", "SSDT", 2, "QCOMM ", "MDRNUFS ", 1)
{
    Scope (\_SB)
    {
        Device (UFS0)
        {
            Name (_HID, "QCOM24A5")
            Name (_UID, Zero)
            // Match the SM8475 Windows resources in Silicium-ACPI's pong DSDT.
            Name (_CCA, Zero)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x01D84000, 0x00015000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 0x129 }
            })

            Device (DEV0)
            {
                Name (_ADR, 8)
                Name (_RMV, Zero)
            }
        }
    }
}
