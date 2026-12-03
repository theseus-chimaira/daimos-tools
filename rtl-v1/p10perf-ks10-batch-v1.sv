// Bounded aggregate timing harness for the prepared KS10 v10 RTL.
// Identity-mapped executive pages 0..377, cold cache, 150 ns T clocks.
// The low page belongs to the bootstrap/EPT, never to the guest image.
`timescale 1ns/1ps
module tb;
  reg clk=0, rst=1;
  reg [1:4] phase=4'b1001;
  reg run=0, cont=0, exec=0;
  always #18.75 clk=~clk;
  always @(posedge clk) begin
    case(phase)
      4'b1001: phase <= 4'b1100;
      4'b1100: phase <= 4'b0110;
      4'b0110: phase <= 4'b0011;
      default: phase <= 4'b1001;
    endcase
  end
  ks10bus bus();
  wire halt, running, executing, continuing, intr, regs, vma;
  wire [0:35] addr, hr;
  wire [18:35] pc;
  CPU cpu(.rst(rst),.clk(phase[1]),.clkT(phase),.cpuBUS(bus),
    .brHALT(1'b0),.cslRUN(run),.cslHALT(1'b0),.cslCONT(cont),.cslEXEC(exec),
    .cslTIMEREN(1'b0),.cslTRAPEN(1'b1),.cslCACHEEN(1'b1),.cslKSSPEED(1'b1),
    .cslINTRI(1'b0),.cslINTRO(intr),.cpuADDRO(addr),.cpuHALT(halt),
    .cpuRUN(running),.cpuEXEC(executing),.cpuCONT(continuing),
    .cpuPC(pc),.cpuHR(hr),.regsLOAD(regs),.vmaLOAD(vma));
  reg [0:35] mem[0:262143];
  wire [17:0] ma=bus.busADDRO[18:35];
  wire cir_read=bus.busADDRO[10] && bus.busADDRO[3] &&
                bus.busADDRO[8] && bus.busADDRO[14:17]==0 &&
                ma==18'o200000 && !bus.busADDRO[5];
  assign bus.busREQI=1'b1;
  assign bus.busINTRI=7'b0;
  assign bus.busADDRI=36'b0;
  assign bus.busACKI=bus.busREQO && (!bus.busADDRO[10] || cir_read);
  assign bus.busDATAI=bus.busADDRO[10] ? 36'o254000000100 : mem[ma];

  string fixture, examine;
  integer entry, base, endcode, fd, address, rc, row;
  longint unsigned budget, clocks=0, ticks=0, last_tick=0, last_clock=0;
  longint unsigned total=0, elapsed=0, hits=0, traps=0;
  longint unsigned counts[512], times[512];
  integer previous=-1, op;
  reg active=0, terminal=0;
  reg [17:0] stop_pc;
  wire [17:0] ir_address=cpu.vmaREG[18:35];
  always @(posedge phase[1]) begin
    if (!rst && bus.busREQO &&
        ((bus.busADDRO[10] && !cir_read) ||
         (!bus.busADDRO[10] && bus.busADDRO[16:17]!=0)))
      $fatal(1,"unsupported bus address %012o",bus.busADDRO);
    if (!rst && bus.busREQO && bus.busACKI && bus.busADDRO[5] && !bus.busADDRO[10]) begin
      if (active && ma<18'o1000) $fatal(1,"guest wrote reserved low core");
      mem[ma] <= bus.busDATAO;
    end
    if (!rst) begin
      clocks=clocks+1;
      if (cpu.uTIMING.tclkTICK) ticks=ticks+1;
      if (cpu.memory_rejected || cpu.uMOS.refresh_error)
        $fatal(1,"unsupported memory transaction or overdue refresh");
      // The pager deliberately raises pageFAIL on an empty translation
      // slot; that is the ordinary microcoded page-table refill path.
      // Admit only an executive virtual miss in the identity-mapped
      // guest range. Other dispatches (interrupt, NXM, protection) fail.
      if (active && cpu.pageFAIL && cpu.clkenDP &&
          (cpu.uDISP_PF.dispatch!=4'o12 || cpu.vmaREG[0] ||
           cpu.vmaREG[8] || ir_address<18'o1000 ||
           ir_address>=18'o400000))
        $fatal(1,"unsupported page dispatch %02o VMA=%012o PC=%06o",
          cpu.uDISP_PF.dispatch,cpu.vmaREG,pc);
      if (active && cpu.cache_accept) hits=hits+1;
      if (cpu.clkenEX && cpu.uDROM.loadIR) begin
        if (!active && !terminal && ir_address==entry && !bus.busADDRO[10])
          active=1;
        // The executive arithmetic-overflow trap executes its monitor
        // instruction at physical 421. Charge this nested execution to
        // the preceding guest instruction, including the return path.
        // This is the same JFCL vector used by the DSKFA reference run.
        if (active && previous>=0 && cpu.vmaREG==36'o045000000421 &&
            cpu.dbus==36'o255000000000) begin
          traps=traps+1;
        end else if (active) begin
          if (ir_address<base || ir_address>=endcode)
            $fatal(1,"instruction outside guest image %06o",ir_address);
          if (previous>=0) begin
            if (ticks<=last_tick || ticks-last_tick!=clocks-last_clock)
              $fatal(1,"T clock interval mismatch");
            counts[previous]=counts[previous]+1;
            times[previous]=times[previous]+ticks-last_tick;
            elapsed=elapsed+ticks-last_tick;
            total=total+1;
          end
          if (total>=budget) $fatal(1,"guest step budget exceeded");
          op=cpu.dbus[0:8];
          if (cpu.dbus==36'o254200000000) begin
            terminal=1; active=0; stop_pc=ir_address;
          end else begin
            if (op<9'o100 || op==9'o256 || op>=9'o700 ||
                (op==9'o254 && cpu.dbus[9:12]!=0))
              $fatal(1,"unsupported guest instruction %012o",cpu.dbus);
            previous=op; last_tick=ticks; last_clock=clocks;
          end
        end
      end
      // Bound microcode hangs even if no new instruction is fetched.
      if (clocks>100000+budget*4096) $fatal(1,"clock budget exceeded");
    end
  end
  initial begin
    if (!$value$plusargs("fixture=%s",fixture) ||
        !$value$plusargs("examine=%s",examine) ||
        !$value$plusargs("entry=%d",entry) ||
        !$value$plusargs("base=%d",base) ||
        !$value$plusargs("endcode=%d",endcode) ||
        !$value$plusargs("budget=%d",budget)) $fatal(1,"missing batch arguments");
    if (base<512 || entry<base || entry>=endcode || endcode>131072 || !budget)
      $fatal(1,"invalid guest range");
    $readmemh(fixture,mem);
    // Same executive KI-style cacheable page descriptors as DSKFA.
    for (integer p=0;p<128;p=p+1)
      mem[18'o600+p]=((36'o520000+2*p)<<18)|(36'o520000+2*p+1);
    mem[18'o100]=36'o701200020000; // WREBR 20000, EPT at page 0
    mem[18'o101]=36'o400740000000; // SETZ 17, (upstream initial stack seed)
    mem[18'o102]=36'o254000000000|36'(entry);
    mem[18'o421]=36'o255000000000; // executive arithmetic-overflow trap
    repeat (20) @(negedge phase[1]); rst=0;
    wait(halt);
    @(negedge phase[1]); run=1; exec=1; cont=1;
    @(negedge phase[1]); run=0; exec=0; cont=0;
    wait(!halt); wait(halt);
    @(negedge phase[1]);
    if (!terminal) $fatal(1,"unexpected CPU halt");
    $display("P10RUN_STOP_V1 HALT %06o %0d",stop_pc,total+1);
    fd=$fopen(examine,"r"); if (!fd) $fatal(1,"missing examine file");
    row=0;
    while (!$feof(fd)) begin
      rc=$fscanf(fd,"%o\n",address);
      if (rc!=1 || address<0 || address>=131072) $fatal(1,"invalid examine address");
      $display("P10RUN_WORD_V1 %0d %06o %012o",row,18'(address),
          address<16 ? cpu.uRAMFILE.ram[address] : mem[address]);
      row=row+1;
    end
    $fclose(fd);
    $display("KSRTL_BATCH_V1 %0d %0d %0d %0d",total,elapsed,hits,traps);
    for (integer i=0;i<512;i=i+1)
      if (counts[i]) $display("KSRTL_OP_V1 %03o %0d %0d",9'(i),counts[i],times[i]);
    $display("KSRTL_END_V1");
    $finish;
  end
endmodule
