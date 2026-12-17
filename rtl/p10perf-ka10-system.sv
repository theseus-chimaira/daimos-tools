// Restricted KA10 system; memory keeps running after the CPU is frozen.
module ka10_rtl_system(
    input wire clk, cpu_clk, reset,
    input wire sw_power, key_sta_sw,
    input wire [17:0] start_address,
    output wire memory_idle
);
    wire rd, wr, rq, wr_rs, ack, rd_rs, fmc;
    wire [18:21] sel;
    wire [21:35] ma;
    wire [0:35] cpu_data, mem_data;
    wire [0:35] bus_data = cpu_data | mem_data;
    wire [0:35] io_data;
    wire [17:0] av_address;
    wire av_read, av_write, av_waitrequest;
    wire [35:0] av_writedata, av_readdata;

    ka10 ka10(
        .clk(cpu_clk), .reset(reset), .sw_power(sw_power),
        .key_stop_sw(1'b0), .key_exa_sw(1'b0),
        .key_ex_nxt_sw(1'b0), .key_dep_sw(1'b0),
        .key_dep_nxt_sw(1'b0), .key_reset_sw(1'b0),
        .key_exe_sw(1'b0), .key_sta_sw(key_sta_sw),
        .key_rdi_sw(1'b0), .key_cont_sw(1'b0),
        .key_sing_inst(1'b0), .key_sing_cycle(1'b0),
        .key_adr_inst(1'b0), .key_adr_rd(1'b0),
        .key_adr_wr(1'b0), .key_adr_stop(1'b0),
        .key_adr_brk(1'b0), .key_par_stop(1'b0),
        .key_nxm_stop(1'b0), .key_repeat_sw(1'b0),
        .ds(36'b0), .as(start_address),
        .membus_rd_rq(rd), .membus_wr_rq(wr),
        .membus_rq_cyc(rq), .membus_wr_rs(wr_rs),
        .membus_sel(sel), .membus_ma(ma), .membus_fmc_select(fmc),
        .membus_mb_out(cpu_data), .membus_addr_ack(ack),
        .membus_rd_rs(rd_rs), .membus_mb_in(bus_data),
        .iobus_iob_out(io_data), .iobus_iob_in(io_data),
        .iobus_pi_req(7'b0), .iobus_iob_dr_split(1'b0),
        .iobus_rdi_data(1'b0),
        .sc_stop_sw(1'b0), .fm_enable_sw(1'b1),
        .key_repeat_bypass_sw(1'b0), .mi_prog_dis_sw(1'b0),
         .rdi_sel(7'o21),
        .s_address(18'b0), .s_write(1'b0), .s_read(1'b0),
        .s_writedata(36'b0), .s_readdata(), .s_waitrequest(),
        // Unused outputs: no I/O or operator display in this batch domain.
        .iobus_iob_poweron(), .iobus_iob_reset(), .iobus_datao_clear(),
        .iobus_datao_set(), .iobus_cono_clear(), .iobus_cono_set(),
        .iobus_iob_fm_datai(), .iobus_iob_fm_status(), .iobus_rdi_pulse(),
        .iobus_ios(), .ind_run(), .ind_pi_on(),
        .pwr_on_ind(), .ind_prog_stop(), .ind_user(),
        .ind_mem_stop(), .ind_pih(), .ind_pir(),
        .ind_pio(), .ind_iob_req(), .ind_pc_reg(),
        .ind_ir_reg(), .ind_ma_reg(), .ind_mi_reg(),
        .ind_mi_prog(), .ind_ar(), .ind_ar_reg(),
        .ind_br_reg(), .ind_mq_reg(), .ind_ad(),
        .ind_ad_reg(), .ind_sc(), .ind_sc_reg(),
        .ind_fe_reg(), .ind_scad(), .ind_scad_reg(),
        .ind_ir(), .ind_key(), .ind_opr(),
        .ind_fetch(), .ind_store(), .ind_fma(),
        .ind_pr_reg(), .ind_rl_reg(), .ind_rla_reg(),
        .ind_mem(), .ind_ex(), .ind_pi(),
        .ind_byte(), .ind_cpa(), .ind_misc(),
        .ind_nr(), .ind_as()
    );

`ifdef KA10_MA10
    wire core_idle = !memory.active;
    ka10_ma10 memory(
        .clk(clk), .reset(reset), .power(sw_power),
        .request_cycle(rq && !fmc), .read_request(rd), .write_request(wr),
        .address({sel, ma[22:35]}), .write_restart(wr_rs),
        .write_bus(cpu_data), .address_ack(ack),
        .read_restart(rd_rs), .read_bus(mem_data),
        .m_address(av_address), .m_read(av_read), .m_write(av_write),
        .m_writedata(av_writedata), .m_readdata(av_readdata),
        .m_waitrequest(av_waitrequest)
    );
`else
    wire core_idle = memory.cmc_await_rq;
    core161c #(.memsel_p0(4'b0)) memory(
        .clk(clk), .reset(reset), .power(sw_power),
        .sw_single_step(1'b0), .sw_restart(1'b0),
        .membus_wr_rs_p0(wr_rs), .membus_rq_cyc_p0(rq),
        .membus_rd_rq_p0(rd), .membus_wr_rq_p0(wr),
        .membus_ma_p0(ma), .membus_sel_p0(sel),
        .membus_fmc_select_p0(fmc), .membus_mb_in_p0(bus_data),
        .membus_addr_ack_p0(ack), .membus_rd_rs_p0(rd_rs),
        .membus_mb_out_p0(mem_data),
        .membus_wr_rs_p1(1'b0), .membus_rq_cyc_p1(1'b0),
        .membus_rd_rq_p1(1'b0), .membus_wr_rq_p1(1'b0),
        .membus_ma_p1(15'b0), .membus_sel_p1(4'b0),
        .membus_fmc_select_p1(1'b0), .membus_mb_in_p1(36'b0),
        .membus_addr_ack_p1(), .membus_rd_rs_p1(), .membus_mb_out_p1(),
        .membus_wr_rs_p2(1'b0), .membus_rq_cyc_p2(1'b0),
        .membus_rd_rq_p2(1'b0), .membus_wr_rq_p2(1'b0),
        .membus_ma_p2(15'b0), .membus_sel_p2(4'b0),
        .membus_fmc_select_p2(1'b0), .membus_mb_in_p2(36'b0),
        .membus_addr_ack_p2(), .membus_rd_rs_p2(), .membus_mb_out_p2(),
        .membus_wr_rs_p3(1'b0), .membus_rq_cyc_p3(1'b0),
        .membus_rd_rq_p3(1'b0), .membus_wr_rq_p3(1'b0),
        .membus_ma_p3(15'b0), .membus_sel_p3(4'b0),
        .membus_fmc_select_p3(1'b0), .membus_mb_in_p3(36'b0),
        .membus_addr_ack_p3(), .membus_rd_rs_p3(), .membus_mb_out_p3(),
        .m_address(av_address), .m_read(av_read), .m_write(av_write),
        .m_writedata(av_writedata), .m_readdata(av_readdata),
        .m_waitrequest(av_waitrequest)
    );
`endif
    assign memory_idle = core_idle && !av_read && !av_write && !mem16k.we;
    memory_16k mem16k(.clk(clk), .reset(~reset),
        .s_address(av_address), .s_write(av_write), .s_read(av_read),
        .s_writedata(av_writedata), .s_readdata(av_readdata),
        .s_waitrequest(av_waitrequest));
endmodule
