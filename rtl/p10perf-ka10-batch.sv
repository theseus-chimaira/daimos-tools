// KA10 RTL execution adapter: original AAP 161C or experimental MA10.
`timescale 1ns/1ns
module ka10_batch;
    wire clk, reset_p;
    wire reset = ~reset_p;
    clock clock(clk, reset_p);
    reg power = 0, start_switch = 0, frozen = 0;
    reg [17:0] start_address, stop_pc;
    string stop_reason;
    longint unsigned freeze_cycle;
    wire cpu_clk = clk && !frozen;
    wire memory_idle;
    ka10_rtl_system dut(.clk(clk), .cpu_clk(cpu_clk), .reset(reset),
        .sw_power(power), .key_sta_sw(start_switch),
        .start_address(start_address), .memory_idle(memory_idle));

    string fixture, examine;
    // The loader entry must be initialized; guest-written code may run
    // anywhere in the allocated image, including BSS and its stack.
    integer entry, base, endcode, endimage;
    longint unsigned budget, count = 0;
    integer fd, rc, index, address;
    reg [17:0] fetch_pc;
    reg [0:8] opcode;
    reg [0:3] ac;
    reg seen_run = 0, pending = 0, decoded = 0;
    longint unsigned cycle = 0, start_cycle = 0, intervals = 0;
    longint unsigned ticks = 0;
    // A long BLT is bounded by the address space and by progress
    // between word iterations, not by the duration of a scalar op.
    longint unsigned progress_cycle = 0;
    integer blt_words = 0;

    // A discarded PC fetch is not an executed instruction. Account
    // for entry overhead separately from the vector instruction.
    reg discarded = 0, vector_slot = 0;
    reg xct_pending = 0, xct_slot = 0;
    reg [17:0] xct_pc;
    // A monitor UUO executes the faulting instruction's trap cycle,
    // then a separate vector instruction. Keep trap overhead out of
    // ordinary opcode timing, but charge both slots to the budget.
    reg uuo_pending = 0, uuo_slot = 0;
    // Local user UUOs use the relocated 040/041 pair and retain USER.
    reg uuo_local = 0;
    reg [17:0] uuo_pc, uuo_address;
    longint unsigned uuo_count = 0;

    reg [17:0] interrupted_pc;
    reg address_pending = 0;
    reg overflow_slot = 0;
    // Only a single ordinary failed fetch is qualified. Its missing
    // memory grant makes grant-to-grant totals unavailable for the guest.
    reg [1:0] fetch_fault = 0;
    reg fetch_fault_seen = 0, fault_decode = 0;


`ifdef KA10_MA10
    // Actual core acceptance, not the earlier IT0 request initiation.
    // Keep the two boundaries separate. A frozen STEP_LIMIT has no
    // following fetch, so its last IT0 interval cannot be attributed.
    reg waiting_fetch = 0, have_fetch = 0;
    // The instruction report uses virtual PCs. Compare the accepted
    // core address with the lower segment's translated physical PC.
    wire relocated_fetch = !vector_slot && (!uuo_slot || uuo_local) && dut.ka10.ex_user &&
                           !dut.ka10.ex_trap_cond;
    wire [17:0] physical_fetch = relocated_fetch ?
        fetch_pc + {dut.ka10.rl, 10'b0} : fetch_pc;

    reg [0:8] preceding_opcode;
    longint unsigned last_grant, grant_intervals = 0, grant_ticks = 0;
    longint unsigned grant_counts [0:511];
    longint unsigned grant_costs [0:511];
`endif

    task automatic finish_batch(input string reason, input reg [17:0] pc);
        reg [0:35] value;
        integer op;
        begin
            $display("P10RUN_STOP_V1 %s %06o %0d", reason, pc, count);
            fd = $fopen(examine, "r");
            if (!fd) $fatal(1, "cannot open examine file");
            index = 0;
            rc = $fscanf(fd, "%o", address);
            while (rc == 1) begin
                if (address < 0 || address >= 16384)
                    $fatal(1, "examine outside 16K");
                if (address < 16)
                    value = dut.ka10.fmem[address];
                else
                    value = dut.mem16k.ram.ram[address];
                $display("P10RUN_WORD_V1 %0d %06o %012o", index,
                         address[17:0], value);
                index = index + 1;
                rc = $fscanf(fd, "%o", address);
            end
            if (!$feof(fd)) $fatal(1, "bad examine record");
            $fclose(fd);
            // Exploratory intervals only, not a P10PERF MA10 profile.
`ifdef KA10_MA10
            $display("KA10_RTL_MA10_EXPERIMENTAL %0d %0d", intervals, ticks);
            if (waiting_fetch)
                $fatal(1, "incomplete MA10 instruction fetch observation");
            if (!fetch_fault_seen) begin
                if (grant_intervals + uuo_count + 1 != count)
                    $fatal(1, "incomplete MA10 instruction fetch accounting");
                $display("KA10_RTL_FETCH_TOTAL %0d %0d", grant_intervals, grant_ticks);
                for (op = 0; op < 512; op = op + 1)
                    if (grant_counts[op])
                        $display("KA10_RTL_FETCH_OP %03o %0d %0d", op[8:0],
                                 grant_counts[op], grant_costs[op]);
            end
`else
            $display("KA10_RTL_161C %0d %0d", intervals, ticks);
`endif
            $finish;
        end
    endtask

    initial begin: initialize
        integer i;
        if (!$value$plusargs("fixture=%s", fixture) ||
            !$value$plusargs("examine=%s", examine) ||
            !$value$plusargs("entry=%d", entry) ||
            !$value$plusargs("base=%d", base) ||
            !$value$plusargs("endcode=%d", endcode) ||
            !$value$plusargs("endimage=%d", endimage) ||
            !$value$plusargs("budget=%d", budget) ||
            base < 512 || entry < base || entry >= endcode ||
            endimage < endcode || endimage > 16384 || budget == 0)
            $fatal(1, "invalid KA10 RTL request");
`ifdef KA10_MA10
        for (i = 0; i < 512; i = i + 1) begin
            grant_counts[i] = 0;
            grant_costs[i] = 0;
        end
`endif
        // Match AAP's original simulation power-on/start sequence.
        start_address = entry[17:0];
        for (i = 0; i < 16384; i = i + 1)
            dut.mem16k.ram.ram[i] = 0;
        for (i = 0; i < 16; i = i + 1)
            dut.ka10.fmem[i] = 0;
        $readmemh(fixture, dut.mem16k.ram.ram);
        #20 power = 1;
        #980 start_switch = 1;
        #1200 start_switch = 0;
    end

    // Freeze while clock is low, before consuming the following IT0.
    // The core-memory controller and RAM keep their ungated clock.
    task automatic request_finish(input string reason, input reg [17:0] pc);
        begin
            frozen = 1;
            stop_reason = reason;
            stop_pc = pc;
            freeze_cycle = cycle;
        end
    endtask

    // Sample stable pulse enables half a clock before consumption.
    // IT0-to-IT0 intervals are unchanged by this fixed phase.
    always @(negedge clk) begin
        cycle = cycle + 1;
        if (frozen) begin
            if (memory_idle)
                finish_batch(stop_reason, stop_pc);
            if (cycle - freeze_cycle > 20000)
                $fatal(1, "KA10 memory did not drain");
        end else if (!reset) begin
            // PI entry may follow a discarded fetch, a byte phase,
            // or a completed indirect address request (AT4 -> IT1).
            if (dut.ka10.pi_ov && !overflow_slot &&
                !(pending && decoded && vector_slot && opcode == 9'o700 && (ac == 0 || ac == 2)))
                $fatal(1, "unsupported PI overflow vector");
            if (dut.ka10.pi_t0 && !discarded && !dut.ka10.pi_ov)
                $fatal(1, "unsupported PI entry boundary");
            if (dut.ka10.at4 && pending && decoded)
                address_pending = 1;
            if (pending && !decoded && !vector_slot && !uuo_slot && !xct_slot &&
                (dut.ka10.mc_illeg_adr || dut.ka10.mc_nxm_rst)) begin
                if (fetch_fault_seen || (dut.ka10.mc_illeg_adr && dut.ka10.mc_nxm_rst))
                    $fatal(1, "unsupported repeated instruction fetch fault");
                fetch_fault = dut.ka10.mc_illeg_adr ? 2'd1 : 2'd2;
                fetch_fault_seen = 1;
`ifdef KA10_MA10
                if (!waiting_fetch || !have_fetch)
                    $fatal(1, "unexpected fault after MA10 fetch grant");
                waiting_fetch = 0;
`endif
            end
            if (dut.ka10.it1 && pending && !decoded && !vector_slot && !uuo_slot && !xct_slot) begin
                if (fetch_fault != 0) begin
                    if (dut.ka10.ir != 0 || dut.ka10.ar != 0 || dut.ka10.ma != fetch_pc)
                        $fatal(1, "invalid failed instruction fetch response");
                    $display("KA10_RTL_IFETCH_FAULT %06o %s %s %0d", fetch_pc,
                        fetch_fault == 1 ? "PROTECTION" : "NXM",
                        dut.ka10.pi_rq ? "PI" : "UUO", cycle - start_cycle);
                    fault_decode = 1;
                    fetch_fault = 0;
                end else if (int'(fetch_pc) < base || int'(fetch_pc) >= endimage)
                    $fatal(1, "successful fetch outside allocated image");
            end
            if (dut.ka10.it1 && dut.ka10.pi_rq) begin
                if (!pending || discarded || vector_slot || uuo_slot || dut.ka10.pi_cyc)
                    $fatal(1, "unsupported interrupted instruction");
                if (decoded) begin
                    // BYT7A or AT4 -> IT1: close the partial interval
                    // without an extra instruction fetch, then measure PI.
                    if (dut.ka10.pc != fetch_pc ||
                        !(address_pending || (opcode >= 9'o134 && opcode <= 9'o137 &&
                          dut.ka10.byf5 && dut.ka10.byf6)))
                        $fatal(1, "unsupported interrupted instruction");
                    intervals = intervals + 1;
                    ticks = ticks + cycle - start_cycle;
                    $display("KA10_RTL_INTERVAL %06o %03o %0d", fetch_pc, opcode, cycle - start_cycle);
                    start_cycle = cycle;
`ifdef KA10_MA10
                    if (!have_fetch || waiting_fetch)
                        $fatal(1, "missing partial instruction fetch");
                    grant_intervals = grant_intervals + 1;
                    grant_ticks = grant_ticks + cycle - last_grant;
                    grant_counts[opcode] = grant_counts[opcode] + 1;
                    grant_costs[opcode] = grant_costs[opcode] + cycle - last_grant;
                    last_grant = cycle;
`endif
                end else begin
                    if (dut.ka10.ma != fetch_pc)
                        $fatal(1, "unsupported interrupted instruction");
                    count = count - 1;
                end
                interrupted_pc = fetch_pc;
                discarded = 1;
                pending = 0;
            end
            if (dut.ka10.it1) begin
                // A clock-driven indirect loop can span one 60 Hz
                // period (833334 clocks). Extend the existing progress
                // watchdog only for returned addresses, with a fixed
                // one-million-tick bound on the incomplete instruction.
                if (address_pending && dut.ka10.cpa_clk_en &&
                    cycle - start_cycle < 1000000)
                    progress_cycle = cycle;
                address_pending = 0;
            end
            if (dut.ka10.run)
                seen_run = 1;
            if (dut.ka10.it0 && dut.ka10.run) begin
                if (pending) begin
                    if (!decoded) $fatal(1, "missing IT1");
                    if (uuo_pending) begin
                        if (!dut.ka10.e_uuof || (dut.ka10.ex_ill_op == uuo_local) ||
                            !dut.ka10.e_xctf || dut.ka10.pi_cyc ||
                            dut.ka10.pc != fetch_pc || dut.ka10.ma != uuo_address)
                            $fatal(1, "unsupported monitor UUO boundary");
                        uuo_pc = fetch_pc;
                        uuo_count = uuo_count + 1;
                        $display("KA10_RTL_UUO_ENTRY %06o %06o %03o %0d",
                                 fetch_pc, uuo_address + 18'd1, opcode, cycle - start_cycle);
                    end else begin
                        intervals = intervals + 1;
                        ticks = ticks + cycle - start_cycle;
                        $display("KA10_RTL_INTERVAL %06o %03o %0d",
                                 fetch_pc, opcode, cycle - start_cycle);
                    end
                end
                if (count == budget) begin
                    if (xct_pending)
                        $fatal(1, "incomplete XCT at limit");
                    if (uuo_pending)
                        $fatal(1, "incomplete monitor UUO at limit");
                    if (discarded || dut.ka10.pi_cyc)
                        $fatal(1, "incomplete PI entry at limit");
                    request_finish("STEP_LIMIT", dut.ka10.pc);
                end else begin
                    overflow_slot = dut.ka10.pi_cyc && dut.ka10.pi_ov;
                    if (overflow_slot && (!vector_slot || discarded || !pending ||
                        !decoded || opcode != 9'o700 || (ac != 0 && ac != 2) ||
                        dut.ka10.pc != interrupted_pc || fetch_pc[0]))
                        $fatal(1, "unsupported PI overflow boundary");
                    vector_slot = dut.ka10.pi_cyc;
                    uuo_slot = uuo_pending;
                    xct_slot = xct_pending;
                    xct_pending = 0;
                    uuo_pending = 0;
                    if (uuo_slot) begin
                        if (discarded || vector_slot)
                            $fatal(1, "overlapping trap vectors");
                        fetch_pc = uuo_address + 18'd1;
                    end else if (xct_slot) begin
                        if (discarded || vector_slot || dut.ka10.e_uuof ||
                            !dut.ka10.e_xctf || dut.ka10.pc != xct_pc ||
                            int'(dut.ka10.ma) < base || int'(dut.ka10.ma) >= endimage)
                            $fatal(1, "unsupported XCT boundary");
                        fetch_pc = dut.ka10.ma;
                    end else if (dut.ka10.e_uuof || dut.ka10.e_xctf)
                        $fatal(1, "unsupported execution vector");
                    else if (overflow_slot) begin
                        if (dut.ka10.ma != 0 || dut.ka10.ma_trap_offset ||
                            fetch_pc != 18'o40 + {14'b0, dut.ka10.pi_enc, 1'b0})
                            $fatal(1, "unsupported PI overflow address");
                        fetch_pc = fetch_pc + 1;
                        $display("KA10_RTL_PI_OVERFLOW %06o %06o %0d",
                                 interrupted_pc, fetch_pc, cycle - start_cycle);
                    end else if (vector_slot) begin
                        if (!discarded || dut.ka10.pc != interrupted_pc ||
                            dut.ka10.ma != 0 || dut.ka10.ma_trap_offset ||
                            dut.ka10.pi_enc == 0)
                            $fatal(1, "unsupported PI vector address");
                        fetch_pc = 18'o40 + {14'b0, dut.ka10.pi_enc, 1'b0};
                        $display("KA10_RTL_PI_ENTRY %06o %06o %0d",
                                 interrupted_pc, fetch_pc, cycle - start_cycle);
                        discarded = 0;
                    end else begin
                        if (discarded)
                            $fatal(1, "missing PI vector");
                        if (int'(dut.ka10.pc) < base || int'(dut.ka10.pc) >= endimage) begin
                            // Out-of-allocation fetch is admitted only as a
                            // candidate fault; IT1 must observe the alarm.
                            if (!(dut.ka10.pc >= 18'o40000 ||
                                  (dut.ka10.ex_user || dut.ka10.ex_mode_sync) &&
                                  (dut.ka10.pc >> 10) > dut.ka10.pr))
                                $fatal(1, "fetch outside allocated image");
                        end
                        fetch_pc = dut.ka10.pc;
                    end
`ifdef KA10_MA10
                    if (waiting_fetch)
                        $fatal(1, "missing MA10 instruction fetch");
                    waiting_fetch = 1;
                    preceding_opcode = opcode;
`endif
                    fault_decode = 0;
                    start_cycle = cycle;
                    progress_cycle = cycle;
                    blt_words = 0;
                    count = count + 1;
                    pending = 1;
                    decoded = 0;
                end
            end
`ifdef KA10_MA10
            if (waiting_fetch && dut.memory.accept) begin
                if (relocated_fetch && (fetch_pc[17] ||
                    fetch_pc[17:10] > dut.ka10.pr || physical_fetch >= 18'o40000))
                    $fatal(1, "unsupported relocated instruction fetch");
                if (!dut.rd || dut.wr || dut.memory.address != physical_fetch)
                    $fatal(1, "unexpected MA10 instruction fetch address");
                if (!fetch_fault_seen) begin
                    if (uuo_slot) begin
                        if (!have_fetch)
                            $fatal(1, "missing monitor UUO fetch");
                        $display("KA10_RTL_UUO_FETCH %06o %06o %03o %0d",
                                 uuo_pc, fetch_pc, preceding_opcode, cycle - last_grant);
                    end else if (vector_slot && !overflow_slot) begin
                        if (!have_fetch)
                            $fatal(1, "missing discarded PI fetch");
                        $display("KA10_RTL_PI_FETCH %06o %06o %0d",
                                 interrupted_pc, fetch_pc, cycle - last_grant);
                    end else if (have_fetch) begin
                        grant_intervals = grant_intervals + 1;
                        grant_ticks = grant_ticks + cycle - last_grant;
                        grant_counts[preceding_opcode] = grant_counts[preceding_opcode] + 1;
                        grant_costs[preceding_opcode] = grant_costs[preceding_opcode] +
                                                        cycle - last_grant;
                    end
                end
                last_grant = cycle;
                have_fetch = 1;
                waiting_fetch = 0;
            end
`endif
            // AT4 starts another address fetch and IT1. Only the first
            // IT1 belongs to instruction decode; later IT1 must retain
            // opcode and AC, since IR[0:12] is not loaded by AT4.
            if (dut.ka10.it1 && pending && decoded) begin
                if (opcode != dut.ka10.ir[0:8] || ac != dut.ka10.ir[9:12])
                    $fatal(1, "opcode changed during address chain");
            end
            if (dut.ka10.it1 && pending && !decoded) begin
                if (!fault_decode && !vector_slot && !uuo_slot && dut.ka10.ex_user &&
                    (fetch_pc[17] || fetch_pc[17:10] > dut.ka10.pr))
                    $fatal(1, "unsupported user instruction fetch");
                opcode = dut.ka10.ir[0:8];
                ac = dut.ka10.ir[9:12];
                if (overflow_slot && (opcode != 9'o264 || ac != 0))
                    $fatal(1, "unsupported odd PI vector instruction");
                if (vector_slot && (dut.ka10.ma != fetch_pc ||
                    !(opcode == 9'o264 && ac == 0 ||
                      opcode == 9'o260 || opcode == 9'o265 || opcode == 9'o266 ||
                      opcode == 9'o254 && ac == 0 || opcode == 9'o350 ||
                      opcode == 9'o700 && ac < 4) ||
                    !dut.ka10.pi_cyc))
                    $fatal(1, "unsupported PI vector instruction");
                if (uuo_slot && (dut.ka10.ma != fetch_pc ||
                    opcode != 9'o264 || ac != 0 ||
                    (dut.ka10.ex_ill_op == uuo_local) ||
                    dut.ka10.ir[13:17] != 0))
                    $fatal(1, "unsupported monitor UUO vector");
                // Initial domain: scalar, direct and indexed memory,
                // read/pause, tested byte/shift/multiply/IDIVI/BLT and basic control.
                // Trap/XCT and external I/O are not admitted.
                // Internal APR/PI control/status is restricted below.
                case (opcode)
                    9'o000, 9'o001, 9'o002, 9'o003, 9'o004, 9'o005, 9'o006, 9'o007, 9'o010,
                    9'o011, 9'o012, 9'o013, 9'o014, 9'o015, 9'o016, 9'o017, 9'o020,
                    9'o021, 9'o022, 9'o023, 9'o024, 9'o025, 9'o026, 9'o027, 9'o030,
                    9'o031, 9'o032, 9'o033, 9'o034, 9'o035, 9'o036, 9'o037,
                    9'o040, 9'o041, 9'o042, 9'o043, 9'o044, 9'o045, 9'o046, 9'o047,
                    9'o050, 9'o051, 9'o052, 9'o053, 9'o054, 9'o055, 9'o056, 9'o057,
                    9'o060, 9'o061, 9'o062, 9'o063, 9'o064, 9'o065, 9'o066, 9'o067,
                    9'o070, 9'o071, 9'o072, 9'o073, 9'o074, 9'o075, 9'o076, 9'o077,
                    9'o100, 9'o101, 9'o102, 9'o103, 9'o104, 9'o105, 9'o106, 9'o107,
                    9'o110, 9'o111, 9'o112, 9'o113, 9'o114, 9'o115, 9'o116, 9'o117,
                    9'o120, 9'o121, 9'o122, 9'o123, 9'o124, 9'o125, 9'o126, 9'o127,
                    9'o130, 9'o131, 9'o141, 9'o151, 9'o161, 9'o171,
                    9'o132,
                    9'o140, 9'o142, 9'o143, 9'o144, 9'o145, 9'o146, 9'o147,
                    9'o150, 9'o152, 9'o153, 9'o154, 9'o155, 9'o156, 9'o157,
                    9'o160, 9'o162, 9'o163, 9'o164, 9'o165, 9'o166, 9'o167,
                    9'o170, 9'o172, 9'o173, 9'o174, 9'o175, 9'o176, 9'o177,
                    9'o133, 9'o134, 9'o135, 9'o136, 9'o137,
                    9'o220, 9'o221, 9'o222, 9'o223, 9'o224, 9'o225, 9'o226, 9'o227,
                    9'o232, 9'o233, 9'o234, 9'o236, 9'o237,
                    9'o244, 9'o245, 9'o246, 9'o247, 9'o256, 9'o257,
                    9'o240, 9'o241, 9'o242, 9'o243, 9'o230, 9'o231, 9'o235, 9'o251, 9'o252, 9'o253,
                    9'o200, 9'o201, 9'o202, 9'o203,
                    9'o204, 9'o205, 9'o206, 9'o207,
                    9'o210, 9'o211, 9'o212, 9'o213,
                    9'o214, 9'o215, 9'o216, 9'o217,
                    9'o250, 9'o255, 9'o265, 9'o260, 9'o261, 9'o262, 9'o263, 9'o266, 9'o267,
                    9'o270, 9'o271, 9'o272, 9'o273,
                    9'o274, 9'o275, 9'o276, 9'o277,
                    9'o400, 9'o401, 9'o402, 9'o403, 9'o404, 9'o405, 9'o406, 9'o407,
                    9'o410, 9'o411, 9'o412, 9'o413, 9'o414, 9'o415, 9'o416, 9'o417,
                    9'o420, 9'o421, 9'o422, 9'o423, 9'o424, 9'o425, 9'o426, 9'o427,
                    9'o430, 9'o431, 9'o432, 9'o433, 9'o434, 9'o435, 9'o436, 9'o437,
                    9'o440, 9'o441, 9'o442, 9'o443, 9'o444, 9'o445, 9'o446, 9'o447,
                    9'o450, 9'o451, 9'o452, 9'o453, 9'o454, 9'o455, 9'o456, 9'o457,
                    9'o460, 9'o461, 9'o462, 9'o463, 9'o464, 9'o465, 9'o466, 9'o467,
                    9'o470, 9'o471, 9'o472, 9'o473, 9'o474, 9'o475, 9'o476, 9'o477,
                    9'o500, 9'o501, 9'o502, 9'o503, 9'o504, 9'o505, 9'o506, 9'o507,
                    9'o510, 9'o511, 9'o512, 9'o513, 9'o514, 9'o515, 9'o516, 9'o517,
                    9'o520, 9'o521, 9'o522, 9'o523, 9'o524, 9'o525, 9'o526, 9'o527,
                    9'o530, 9'o531, 9'o532, 9'o533, 9'o534, 9'o535, 9'o536, 9'o537,
                    9'o540, 9'o541, 9'o542, 9'o543, 9'o544, 9'o545, 9'o546, 9'o547,
                    9'o550, 9'o551, 9'o552, 9'o553, 9'o554, 9'o555, 9'o556, 9'o557,
                    9'o560, 9'o561, 9'o562, 9'o563, 9'o564, 9'o565, 9'o566, 9'o567,
                    9'o570, 9'o571, 9'o572, 9'o573, 9'o574, 9'o575, 9'o576, 9'o577,
                    9'o300, 9'o301, 9'o302, 9'o303, 9'o304, 9'o305, 9'o306, 9'o307,
                    9'o310, 9'o311, 9'o312, 9'o313, 9'o314, 9'o315, 9'o316, 9'o317,
                    9'o320, 9'o321, 9'o322, 9'o323, 9'o324, 9'o325, 9'o326, 9'o327,
                    9'o330, 9'o331, 9'o332, 9'o333, 9'o334, 9'o335, 9'o336, 9'o337,
                    9'o340, 9'o341, 9'o342, 9'o343, 9'o344, 9'o345, 9'o346, 9'o347,
                    9'o360, 9'o361, 9'o362, 9'o363, 9'o364, 9'o365, 9'o366, 9'o367,
                    9'o350, 9'o351, 9'o352, 9'o353,
                    9'o354, 9'o355, 9'o356, 9'o357,
                    9'o370, 9'o371, 9'o372, 9'o373,
                    9'o374, 9'o375, 9'o376, 9'o377,
                    9'o600, 9'o601, 9'o602, 9'o603, 9'o604, 9'o605, 9'o606, 9'o607,
                    9'o610, 9'o611, 9'o612, 9'o613, 9'o614, 9'o615, 9'o616, 9'o617,
                    9'o620, 9'o621, 9'o622, 9'o623, 9'o624, 9'o625, 9'o626, 9'o627,
                    9'o630, 9'o631, 9'o632, 9'o633, 9'o634, 9'o635, 9'o636, 9'o637,
                    9'o640, 9'o641, 9'o642, 9'o643, 9'o644, 9'o645, 9'o646, 9'o647,
                    9'o650, 9'o651, 9'o652, 9'o653, 9'o654, 9'o655, 9'o656, 9'o657,
                    9'o660, 9'o661, 9'o662, 9'o663, 9'o664, 9'o665, 9'o666, 9'o667,
                    9'o670, 9'o671, 9'o672, 9'o673, 9'o674, 9'o675, 9'o676, 9'o677: ;
                    9'o264: if (!vector_slot && !uuo_slot)
                        $fatal(1, "ordinary JSR not qualified");
                    9'o254: if (ac != 0 && ac != 1 && ac != 2 && ac != 4 && ac != 8 && ac != 10)
                        $fatal(1, "unsupported JRST function");
                    // JRST 10 is checked against PIH below.
                    // Internal APR data and APR/PI control/status only.
                    9'o700: if (ac != 3 && ac != 4 && ac != 5 && ac != 12 && ac != 13 &&
                                 !(ac < 4 && (vector_slot || !dut.ka10.ex_user)))
                        $fatal(1, "unsupported APR/PI function");
                    default: $fatal(1, "unsupported opcode %03o", opcode);
                endcase
                if (opcode == 9'o254 && (ac == 8 || ac == 10) &&
                    (dut.ka10.pih == 0 || dut.ka10.ex_user))
                    $fatal(1, "JRST 10 outside interrupt handler");
                // Direct local UUOs 001-037 in either mode, and
                // the previously qualified direct privilege traps.
                if (dut.ka10.ir_uuo) begin
                    if (vector_slot || uuo_slot || xct_slot ||
                        !(opcode <= 9'o127 ||
                          (dut.ka10.ir[13:17] == 0 && dut.ka10.ex_user && !dut.ka10.ex_iot_user &&
                           ((opcode == 9'o700 && (ac == 4 || ac == 5)) ||
                            (opcode == 9'o254 && ac == 4)))))
                        $fatal(1, "user privilege trap not qualified");
                    uuo_local = dut.ka10.ex_user && opcode >= 9'o001 &&
                                opcode <= 9'o037;
                    uuo_address = opcode >= 9'o100 && opcode <= 9'o127 ? 18'o60 : 18'o40;
                    uuo_pending = 1;
                end
                if (opcode == 9'o256) begin
                    if (vector_slot || uuo_slot || dut.ka10.ex_user)
                        $fatal(1, "unsupported XCT context");
                    if (!xct_slot) xct_pc = fetch_pc;
                    xct_pending = 1;
                end
                decoded = 1;
            end
            if (dut.ka10.blt_t1) begin
                if (!pending || !decoded || opcode != 9'o251 ||
                    blt_words == 262144)
                    $fatal(1, "invalid BLT progress");
                blt_words = blt_words + 1;
                progress_cycle = cycle;
            end
            if (seen_run && !dut.ka10.run) begin
                if (!pending || !decoded || opcode != 9'o254 || ac != 4)
                    $fatal(1, "non-HALT stop");
                request_finish("HALT", fetch_pc);
            end
        end
        // A discarded fetch still has an outstanding PI entry.
        // Bound its wait from IT0 or the last completed BLT or bounded clock/address iteration.
        if (!frozen && cycle > 20000 &&
            ((!pending && !discarded) || cycle-progress_cycle > 20000))
            $fatal(1, "KA10 RTL stalled");
    end
endmodule
