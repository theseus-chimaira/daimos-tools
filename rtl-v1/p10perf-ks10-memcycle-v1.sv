// Memory-cycle state used by the KS10 NICOND dispatch.
// DEC EK-0KS10-TM-002 sections 5.4.4.2 and 5.6.1.
// A started cycle stays pending until the wait microinstruction,
// even if the request has already been serviced by fast memory.
`timescale 1ns/1ps
`default_nettype none
module p10perf_ks10_memcycle_v1 (
    input wire clk,
    input wire reset,
    input wire enable,
    input wire start_cycle,
    input wire wait_cycle,
    input wire abort_cycle,
    output reg pending
);
    always @(posedge clk) begin
        if (reset)
            pending <= 1'b0;
        else if (enable) begin
            if (abort_cycle)
                pending <= 1'b0;
            else if (start_cycle)
                // A microinstruction can consume one cycle and start another.
                pending <= 1'b1;
            else if (wait_cycle)
                pending <= 1'b0;
        end
    end
endmodule
`default_nettype wire
