// Restricted Type 166 architectural reference batch.
`timescale 1ns/1ns
module pdp6_batch;
    wire clk, reset_p;
    wire reset = ~reset_p;
    clock clock(clk, reset_p);
    reg power = 0, start_switch = 0, frozen = 0;
    wire cpu_clk = clk && !frozen;
    wire memory_idle;
    reg [17:0] start_address, fetch_pc;
    pdp6_rtl_system dut(.clk(clk), .cpu_clk(cpu_clk), .reset(reset),
        .power(power), .start_switch(start_switch),
        .start_address(start_address), .memory_idle(memory_idle));
    string fixture, examine, reason;
    // The loader entry must be initialized; guest-written code may run
    // anywhere in the allocated image, including BSS and its stack.
    integer entry, base, endcode, endimage;
    longint unsigned budget, count = 0, cycle = 0, progress = 0;
    reg pending = 0, decoded = 0, seen_run = 0;
    reg [0:8] opcode;
    reg [0:3] ac;
    integer unsigned blt_words = 0;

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
            $fatal(1, "invalid PDP-6 RTL request");
        start_address = entry[17:0];
        for (i = 0; i < 16384; i = i+1) dut.mem16k.ram.ram[i] = 0;
        for (i = 0; i < 16; i = i+1) dut.fastmem.ff[i] = 0;
        $readmemh(fixture, dut.mem16k.ram.ram);
        #20 power = 1;
        #980 start_switch = 1;
        #1200 start_switch = 0;
    end

    task automatic finish_batch;
        integer fd, rc, index, address;
        reg [0:35] value;
        begin
            $display("P10RUN_STOP_V1 %s %06o %0d", reason, fetch_pc, count);
            fd = $fopen(examine, "r");
            if (!fd) $fatal(1, "cannot open examine");
            index = 0;
            rc = $fscanf(fd, "%o", address);
            while (rc == 1) begin
                if (address < 0 || address >= 16384)
                    $fatal(1, "examine outside 16K");
                value = address < 16 ? dut.fastmem.ff[address] :
                                      dut.mem16k.ram.ram[address];
                $display("P10RUN_WORD_V1 %0d %06o %012o", index,
                         address[17:0], value);
                index = index + 1;
                rc = $fscanf(fd, "%o", address);
            end
            if (!$feof(fd)) $fatal(1, "bad examine record");
            $fclose(fd);
            $finish;
        end
    endtask

    always @(negedge clk) begin
        cycle = cycle + 1;
        if (frozen) begin
            if (memory_idle) finish_batch();
            if (cycle - progress > 20000)
                $fatal(1, "PDP-6 memory did not drain");
        end else if (!reset) begin
            if (dut.cpu.run) seen_run = 1;
            if (dut.cpu.it0 && dut.cpu.run) begin
                if (pending && !decoded) $fatal(1, "incomplete fetch");
                if (count == budget) begin
                    fetch_pc = dut.cpu.pc;
                    frozen = 1;
                    reason = "STEP_LIMIT";
                end else begin
                    fetch_pc = dut.cpu.pc;
                    if (int'(fetch_pc) < base || int'(fetch_pc) >= endimage)
                        $fatal(1, "fetch outside allocated image");
                    pending = 1;
                    decoded = 0;
                    blt_words = 0;
                    count = count + 1;
                end
                progress = cycle;
            end
            if (!frozen && pending && !decoded && dut.cpu.it1a) begin
                opcode = dut.cpu.mb[0:8];
                ac = dut.cpu.mb[9:12];
                if (opcode < 9'o130 || opcode >= 9'o700 ||
                    opcode == 9'o256 ||
                    (opcode == 9'o254 && ac != 0 && ac != 4))
                    $fatal(1, "unqualified PDP-6 instruction %03o at %06o", opcode, fetch_pc);
                decoded = 1;
            end
            // BLT has no intervening instruction fetch. A completed
            // arithmetic/transfer iteration is real progress, but cannot
            // legitimately exceed the whole installed 16K memory.
            if (!frozen && pending && decoded && opcode == 9'o251 &&
                    dut.cpu.blt_t5a) begin
                blt_words = blt_words + 1;
                if (blt_words > 16384)
                    $fatal(1, "PDP-6 BLT exceeds installed memory span");
                progress = cycle;
            end
            if (dut.cpu.pi_cyc || dut.cpu.ex_user ||
                dut.cpu.mc_illeg_address || dut.cpu.mc_non_exist_mem ||
                dut.cpu.uuo_f1)
                $fatal(1, "unqualified PDP-6 control state");
            if (seen_run && !dut.cpu.run && !frozen) begin
                if (!decoded || opcode != 9'o254 || ac != 4)
                    $fatal(1, "non-HALT stop");
                frozen = 1;
                reason = "HALT";
                progress = cycle;
            end
            if (!frozen && cycle > 20000 && cycle - progress > 20000)
                $fatal(1, "PDP-6 RTL stalled");
        end
    end
endmodule
