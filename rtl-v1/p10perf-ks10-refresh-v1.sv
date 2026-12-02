// T-edge abstraction of MMC9/MMCB, TM-002 5.7.9 and figure 5-31.
// The interval and row counters advance independently of completion.
// An idle request is accepted one edge after terminal count, REF DONE
// follows three edges later, and pending clears on the next edge.
// Array arbitration is an external responsibility: idle means the
// controller can accept a refresh, not merely that the CPU is idle.
// REF ERR is latched; forced hung-write completion is not implemented.
`timescale 1ns/1ps
`default_nettype none
module p10perf_ks10_refresh_v1 (
    input wire clk, reset, array_idle,
    output reg pending,
    output wire active, done,
    output reg error,
    output reg [6:0] row
);
    reg [6:0] interval;
    reg [2:0] phase;
    assign active = phase!=0;
    assign done = phase==3;
    always @(posedge clk) begin
        if (reset) begin
            interval <= 99;
            row <= 0;
            pending <= 0;
            phase <= 0;
            error <= 0;
        end else begin
            if (interval==0) begin
                interval <= 99;
                row <= row-1'b1;
                pending <= 1;
            end else interval <= interval-1'b1;
            // Decode the transition to count 31.
            if (pending && interval==32)
                error <= 1;
            if (phase==0) begin
                if (pending && array_idle)
                    phase <= 1;
            end else if (phase==4) begin
                phase <= 0;
                // Preserve a new request coincident with completion.
                if (interval!=0) pending <= 0;
            end else phase <= phase+1'b1;
        end
    end
endmodule
`default_nettype wire
