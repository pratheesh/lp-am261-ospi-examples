/*
 * E3 linker_overlay_demo: user linker command file, appended after generated/linker.cmd (MEMORY regions OV_STAGE and OV_RUN come from example.syscfg).
 *
 * Two overlay members share ONE run region (UNION) in OCRAM:
 *   .ov_T  the large const table  (input section .ov_cold_const)
 *   .ov_I  cold code              (input section .ov_cold_text)
 * Both are LOADed in OV_STAGE: that is where the JTAG loader / SBL writes the bytes (the PSRAM is not up when the image is loaded).
 * The application copies the stage into the PSRAM once (ov_boot), patches the load address of a RAM copy of each linker-generated copy table
 * to that PSRAM image, and from then on TI copy_in() (<cpy_tbl.h>) brings a member from the PSRAM into the shared run region when it is needed.
 * table(ov_T_tab) / table(ov_I_tab) make the linker generate the copy tables (rec_size, num_recs, {load_addr, run_addr, size}).
 * TI references: tiarmclang user guide 'Using GROUP and UNION Statements' and 'Using Linker-Generated Copy Tables'.
 */
SECTIONS
{
    UNION : run = OV_RUN
    {
        GROUP :
        {
            .ov_T : { *(.ov_cold_const) } palign(32)
        } load = OV_STAGE, table(ov_T_tab)
        GROUP :
        {
            .ov_I : { *(.ov_cold_text) } palign(32)
        } load = OV_STAGE, table(ov_I_tab)
    }
}
