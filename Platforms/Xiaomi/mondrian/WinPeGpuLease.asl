// SPDX-License-Identifier: BSD-2-Clause-Patent
// Standalone replacement candidate for WinPeGpu.asl. Never load both.
// Mondrian factory DT 3e34760:769-772,17282-17301,17560-17570,17790-17802.
// No power methods, register accesses, display resources or reinitialization
// of the bootloader SMMU context. The active firmware does not include this file.
DefinitionBlock ("", "SSDT", 2, "QCOMM ", "K60GPU", 3)
{
    External (\_SB.K9OK, IntObj)
    Scope (\_SB)
    {
        Device (GPU0)
        {
            Name (_HID, "K60G0730")
            Name (_UID, Zero)
            Name (_STR, Unicode ("Qualcomm Adreno 730 (SM8475)"))
            Name (_CLS, Package (3) { 0x03, 0x02, Zero })
            Name (_PXM, Zero)
            Name (_CCA, Zero)
            Name (_STA, 0x0F)
            Name (NINE, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x03D00000, 0x00040000) // 3D core
                Memory32Fixed (ReadWrite, 0x03D40000, 0x00010000) // GMU AO
                Memory32Fixed (ReadWrite, 0x03D50000, 0x00010000) // RSCC
                Memory32Fixed (ReadWrite, 0x03D61000, 0x00000800) // CX debug
                // One owner for the overlapping GMU, GPUCC, iSense and CX regions.
                Memory32Fixed (ReadWrite, 0x03D68000, 0x00037000)
                Memory32Fixed (ReadWrite, 0x03DA0000, 0x00040000) // GPU SMMU
                Memory32Fixed (ReadWrite, 0x0B290000, 0x00010000) // GMU PDC
                // Native board support requires both dedicated V500 TBUs.
                Memory32Fixed (ReadWrite, 0x03DE9000, 0x00001000)
                Memory32Fixed (ReadWrite, 0x03DED000, 0x00001000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 332 }
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 336 }
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 337 }
            })
            Name (SEVN, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x03D00000, 0x00040000) // 3D core
                Memory32Fixed (ReadWrite, 0x03D40000, 0x00010000) // GMU AO
                Memory32Fixed (ReadWrite, 0x03D50000, 0x00010000) // RSCC
                Memory32Fixed (ReadWrite, 0x03D61000, 0x00000800) // CX debug
                // One owner for the overlapping GMU, GPUCC, iSense and CX regions.
                Memory32Fixed (ReadWrite, 0x03D68000, 0x00037000)
                Memory32Fixed (ReadWrite, 0x03DA0000, 0x00040000) // GPU SMMU
                Memory32Fixed (ReadWrite, 0x0B290000, 0x00010000) // GMU PDC
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 332 }
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 336 }
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 337 }
            })
            Method (_CRS, 0, NotSerialized)
            {
                If (CondRefOf (\_SB.K9OK))
                {
                    If (LEqual (\_SB.K9OK, One)) { Return (NINE) }
                }
                Return (SEVN)
            }
        }
    }
}
