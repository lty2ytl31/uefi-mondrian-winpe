// SPDX-License-Identifier: BSD-2-Clause-Patent
// Installed in place of the passive reservation only after the RC0 tests.
// Keep the fixed bridge firmware-owned in the bus-1-only experiment.
// The OEM revision binds this AML to the corresponding MCFG bus range.
#if MONDRIAN_WIFI_EP_ONLY
#define PCI_FIRST One
#define PCI_COUNT One
#define PCI_REV 2
#else
#define PCI_FIRST Zero
#define PCI_COUNT 2
#define PCI_REV 1
#endif
DefinitionBlock ("", "SSDT", 2, "QCOMM ", "K60PCIE2", PCI_REV)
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
                Memory32Fixed (ReadWrite, 0x60000000, 0x00200000)
                Memory32Fixed (ReadWrite, 0x60200000, 0x00100000)
            })
        }
        Device (PCI0)
        {
            Name (_HID, EisaId ("PNP0A08"))
            Name (_CID, EisaId ("PNP0A03"))
            Name (_UID, Zero)
            Name (_SEG, Zero)
            Name (_BBN, PCI_FIRST)
            // DMA4K is firmware-owned. Match the IORT root's conservative
            // non-coherent contract until OS DMA coherency is established.
            Name (_CCA, Zero)
            Name (_STA, 0x0F)
            Name (_PSC, Zero)
            Name (_CRS, ResourceTemplate () {
                WordBusNumber (ResourceProducer, MinFixed, MaxFixed, PosDecode,
                    0, PCI_FIRST, 1, 0, PCI_COUNT)
                DWordMemory (ResourceProducer, PosDecode, MinFixed, MaxFixed,
                    NonCacheable, ReadWrite, 0, 0x60300000, 0x63FFFFFF, 0, 0x03D00000)
            })
            Name (_PRT, Package () {
                Package () { 0xFFFF, 0, 0, 181 },
                Package () { 0xFFFF, 1, 0, 182 },
                Package () { 0xFFFF, 2, 0, 183 },
                Package () { 0xFFFF, 3, 0, 184 }
            })
            // No hotplug, PME, AER, LTR or DPC handoff. Only PCIe caps.
            Method (_OSC, 4, Serialized)
            {
                If (LOr (LNotEqual (ObjectType (Arg3), 3), LLess (SizeOf (Arg3), 4)))
                {
                    Return (Buffer (4) { 2 })
                }
                CreateDWordField (Arg3, 0, STS0)
                If (LNotEqual (Arg0, ToUUID ("33DB4D5B-1FF7-401C-9657-7441C03DD766")))
                {
                    Or (STS0, 4, STS0)
                    Return (Arg3)
                }
                If (LNotEqual (Arg1, 1)) { Or (STS0, 8, STS0) }
                If (LOr (LNotEqual (Arg2, 3), LNotEqual (SizeOf (Arg3), 12)))
                {
                    Or (STS0, 2, STS0)
                    Return (Arg3)
                }
                CreateDWordField (Arg3, 8, CTL0)
                If (And (CTL0, 0xFFFFFFEF)) { Or (STS0, 0x10, STS0) }
                And (CTL0, 0x10, CTL0)
                Return (Arg3)
            }
        }
    }
}
