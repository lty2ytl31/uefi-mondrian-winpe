// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adreno 730v3 on Mondrian. See linux-mondrian 5655859 sm8450.dtsi:2427-2445
// and sm8475-xiaomi-mondrian-gpu.dtsi:3-10. Enumeration only.
DefinitionBlock ("", "SSDT", 2, "QCOMM ", "K60GPU", 1)
{
    Scope (\_SB)
    {
        Device (GPU0)
        {
            // Board-local ID. Do not bind the display stack of another SoC.
            Name (_HID, "K60G0730")
            Name (_UID, Zero)
            Name (_STR, Unicode ("Qualcomm Adreno 730 (SM8475)"))
            Name (_CLS, Package (3) { 0x03, 0x02, Zero }) // 3D controller
            Name (_PXM, Zero)
            Name (_CCA, Zero)
            Name (_STA, 0x0F)

            // Only the 3D core, CX misc and CX debug apertures. The ABL
            // framebuffer, display engine, GMU and SMMU remain independent.
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x03D00000, 0x00040000)
                Memory32Fixed (ReadWrite, 0x03D9E000, 0x00001000)
                Memory32Fixed (ReadWrite, 0x03D61000, 0x00000800)
                // SPI 300 + 32 = GSIV 332
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 332 }
            })
        }
    }
}
