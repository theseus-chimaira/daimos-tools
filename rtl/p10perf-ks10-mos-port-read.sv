// Nominal single-port MOS read scheduler, one clock per 150 ns T tick.
// A clean read response and port release occur six ticks after grant.
// Store completion is conservatively delayed until data and the port
// are available. This is NOT the original split write-command protocol.
// The backing store must return data/ACK in the granted response phase.
`timescale 1ns/1ps
`default_nettype none
module p10perf_ks10_mos_port_read #(
    parameter integer WRITE_RECOVERY = 6
)(
    input wire clk, reset, abort_cycle,
    input wire request, write_cycle, corrected,
    input wire backing_ack,
    output wire backing_request, ack,
    output wire grant, busy
);
    reg active;
    reg writing;
    reg [3:0] remaining;
    reg [3:0] recovery;
    assign busy = active || recovery != 0;
    assign grant = !reset && !abort_cycle && request && !busy;
    wire response = active && remaining == 1;
    assign backing_request = !reset && !abort_cycle && request && response;
    assign ack = backing_request && backing_ack;
    always @(posedge clk) begin
        if (reset) begin
            active <= 0;
            writing <= 0;
            remaining <= 0;
            recovery <= 0;
        end else begin
            if (recovery != 0)
                recovery <= recovery - 1'b1;
            if (abort_cycle || !request) begin
                // An issued read still occupies the port after cancellation.
                if (active && remaining > 1)
                    recovery <= remaining - 1'b1;
                active <= 0;
                remaining <= 0;
            end else if (grant) begin
                active <= 1;
                writing <= write_cycle;
                remaining <= write_cycle ? 4'd1 : (corrected ? 4'd7 : 4'd6);
            end else if (active) begin
                if (remaining > 1)
                    remaining <= remaining - 1'b1;
                else if (ack) begin
                    active <= 0;
                    remaining <= 0;
                    if (writing)
                        recovery <= 4'(WRITE_RECOVERY);
                end
            end
        end
    end
endmodule
`default_nettype wire
