// PDP-6 Type 166 APR, Type 162 fast memory, Type 161C core.
module pdp6_rtl_system(
    input wire clk, cpu_clk, reset, power, start_switch,
    input wire [17:0] start_address,
    output wire memory_idle
);
    wire rd, wr, rq, wr_rs, fmc, core_ack, core_rs, fast_ack, fast_rs;
    wire ack = core_ack | fast_ack;
    wire rd_rs = core_rs | fast_rs;
    wire [18:21] sel;
    wire [21:35] ma;
    wire [0:35] cpu_data, mem_data, fast_data, io_data;
    wire [0:35] bus_data = cpu_data | mem_data | fast_data;
    wire [17:0] av_address;
    wire av_read, av_write, av_waitrequest;
    wire [35:0] av_writedata, av_readdata;

    apr cpu(.clk(cpu_clk), .reset(reset), .sw_power(power),
        .key_start(start_switch), .key_read_in(1'b0),
        .key_mem_cont(1'b0), .key_inst_cont(1'b0),
        .key_mem_stop(1'b0), .key_inst_stop(1'b0), .key_exec(1'b0),
        .key_io_reset(1'b0), .key_dep(1'b0), .key_dep_nxt(1'b0),
        .key_ex(1'b0), .key_ex_nxt(1'b0),
        .sw_addr_stop(1'b0), .sw_mem_disable(1'b0), .sw_repeat(1'b0),
        .datasw(36'b0), .mas(start_address), .sw_rim_maint(1'b0),
        .sw_repeat_bypass(1'b0), .sw_art3_maint(1'b0),
        .sw_sct_maint(1'b0), .sw_split_cyc(1'b0),
        // Front-panel and external-device outputs are not wired in batch mode.
        .power(), .ir(), .mi(), .ar(), .mb(),
        .mq(), .pc(), .ma(), .run(), .mc_stop(),
        .pi_active(), .pih(), .pir(), .pio(), .pr(),
        .rlr(), .rla(), .ff0(), .ff1(), .ff2(),
        .ff3(), .ff4(), .ff5(), .ff6(), .ff7(),
        .ff8(), .ff9(), .ff10(), .ff11(), .ff12(),
        .ff13(), .iobus_iob_poweron(), .iobus_iob_reset(), .iobus_datao_clear(), .iobus_datao_set(),
        .iobus_cono_clear(), .iobus_cono_set(), .iobus_iob_fm_datai(), .iobus_iob_fm_status(), .iobus_rdi_pulse(),
        .iobus_ios(),
        .membus_rd_rq(rd), .membus_wr_rq(wr), .membus_rq_cyc(rq),
        .membus_wr_rs(wr_rs), .membus_ma(ma), .membus_sel(sel),
        .membus_fmc_select(fmc), .membus_mb_out(cpu_data),
        .membus_addr_ack(ack), .membus_rd_rs(rd_rs), .membus_mb_in(bus_data),
        .iobus_iob_out(io_data), .iobus_iob_in(io_data),
        .iobus_pi_req(7'b0), .iobus_dr_split(1'b0), .iobus_rdi_data(1'b0));
    core161c #(.memsel_p0(4'b0)) memory(
        .clk(clk), .reset(reset), .power(power),
        .sw_single_step(1'b0), .sw_restart(1'b0),
        .membus_wr_rs_p0(wr_rs), .membus_rq_cyc_p0(rq),
        .membus_rd_rq_p0(rd), .membus_wr_rq_p0(wr),
        .membus_ma_p0(ma), .membus_sel_p0(sel),
        .membus_fmc_select_p0(fmc), .membus_mb_in_p0(bus_data),
        .membus_addr_ack_p0(core_ack), .membus_rd_rs_p0(core_rs),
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
    fast162_dp #(.memsel_p0(4'b0)) fastmem(
        .clk(clk), .reset(reset), .power(power),
        .sw_single_step(1'b0), .sw_restart(1'b0),
        .membus_wr_rs_p0(wr_rs), .membus_rq_cyc_p0(rq),
        .membus_rd_rq_p0(rd), .membus_wr_rq_p0(wr),
        .membus_ma_p0(ma), .membus_sel_p0(sel),
        .membus_fmc_select_p0(fmc), .membus_mb_in_p0(bus_data),
        .membus_addr_ack_p0(fast_ack), .membus_rd_rs_p0(fast_rs),
        .membus_mb_out_p0(fast_data),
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
        .s_address(18'b0), .s_write(1'b0), .s_read(1'b0),
        .s_writedata(36'b0), .s_readdata(), .s_waitrequest());

    assign memory_idle = memory.cmc_await_rq && !fastmem.fmc_act &&
                         !av_read && !av_write && !mem16k.we;
    memory_16k mem16k(.clk(clk), .reset(~reset), .s_address(av_address),
        .s_write(av_write), .s_read(av_read), .s_writedata(av_writedata),
        .s_readdata(av_readdata), .s_waitrequest(av_waitrequest));
endmodule
