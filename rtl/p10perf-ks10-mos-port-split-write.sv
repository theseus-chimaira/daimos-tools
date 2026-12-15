// Nominal MOS command/data separation, one clock per 150 ns T tick.
// A write reserves the controller before data is ready. The backing
// store sees a write only in the data phase, and the CPU consumes it
// only after ACK. Recovery is an explicit experimental parameter.
// No claim of exact historical sub-clock or refresh timing.
`timescale 1ns/1ps
`default_nettype none
module p10perf_ks10_mos_port_split_write #(
    parameter integer WRITE_RECOVERY = 6
)(
    input wire clk, reset, abort_cycle,
    input wire request, write_cycle, write_ready, corrected,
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
    // At least one edge separates command grant and write data.
    wire response = active && (writing ? write_ready : remaining == 1);
    assign backing_request = !reset && !abort_cycle && request && response;
    assign ack = backing_request && backing_ack;
    wire [3:0] after_edge = remaining > 1 ? remaining - 1'b1 : 4'd0;

    initial begin
        if (WRITE_RECOVERY < 1 || WRITE_RECOVERY > 15)
            $fatal(1,"unsupported MOS write recovery");
    end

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
                // A cancelled command cannot deliver data. Keep the
                // minimum already reserved interval unavailable.
                if (active && remaining > 1)
                    recovery <= after_edge;
                active <= 0;
                remaining <= 0;
            end else if (grant) begin
                active <= 1;
                writing <= write_cycle;
                remaining <= (!write_cycle && corrected) ? 4'd7 : 4'd6;
            end else if (active) begin
                if (remaining > 1)
                    remaining <= remaining - 1'b1;
                if (ack) begin
                    active <= 0;
                    remaining <= 0;
                    if (writing)
                        recovery <= after_edge > 4'(WRITE_RECOVERY) ?
                                    after_edge : 4'(WRITE_RECOVERY);
                end
            end
        end
    end
endmodule
`default_nettype wire
