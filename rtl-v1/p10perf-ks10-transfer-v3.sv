// Memory transfer lifecycle for the KS10 timing experiment.
// One transaction is presented at a time. "begin_cycle" establishes
// a new transaction at the following clock; "consume" retires the old
// one. The caller must keep its address and operation stable until then.
// Cache hits satisfy pure reads, while stores always reach main memory.
// This interface is deliberately independent of the FPGA's held bus ACK.
`timescale 1ns/1ps
`default_nettype none
module p10perf_ks10_transfer_v3 (
    input wire clk,
    input wire reset,
    input wire begin_cycle,
    input wire consume,
    input wire abort_cycle,
    input wire request,
    input wire read_cycle,
    input wire write_cycle,
    input wire write_test,
    input wire write_ready,
    input wire [35:0] write_data,
    input wire cache_hit,
    input wire [35:0] cache_data,
    input wire memory_ack,
    input wire [35:0] memory_data,
    output wire memory_request,
    output wire ready,
    output wire [35:0] result,
    output wire cache_accept,
    output wire memory_complete,
    output wire cache_fill,
    output wire [35:0] fill_data,
    output wire pending,
    output wire complete
);
    reg active;
    reg served;
    reg [35:0] saved_data;

    // DEC TM-002 section 5.6: a pure write test checks mapping
    // permission in the CPU, not MOS memory. The caller has already
    // rejected an invalid or nonwriteable page. A combined read/write
    // request must be split into separate transactions by the caller.
    wire legal = !(read_cycle && write_cycle) &&
                 (read_cycle || write_cycle || write_test);
    wire eligible = active && request && legal && !abort_cycle && !reset;
    wire local_test = write_test && !read_cycle && !write_cycle;
    wire use_cache = read_cycle && !write_cycle && cache_hit;
    wire issue = eligible && !served;
    // A write command reserves the port before its data exists.
    assign memory_request = issue && !local_test && !use_cache;
    assign cache_accept = issue && use_cache;
    assign memory_complete = memory_request && memory_ack &&
                             (!write_cycle || write_ready);
    assign ready = eligible && (served || local_test || cache_accept || memory_complete);
    assign result = !ready ? 36'b0 :
                    served ? saved_data :
                    cache_accept ? cache_data :
                    read_cycle ? memory_data : 36'b0;
    assign cache_fill = memory_complete && (read_cycle || write_cycle);
    assign fill_data = write_cycle ? write_data : memory_data;
    assign pending = active;
    assign complete = served;

    always @(posedge clk) begin
        if (reset || abort_cycle) begin
            active <= 1'b0;
            served <= 1'b0;
            saved_data <= 36'b0;
        end else if (begin_cycle) begin
            // The previous completion may still produce its fill
            // on this edge. Never carry it into the new transaction.
            active <= 1'b1;
            served <= 1'b0;
        end else if (consume) begin
            active <= 1'b0;
            served <= 1'b0;
        end else if ((local_test && eligible) || cache_accept || memory_complete) begin
            served <= 1'b1;
            saved_data <= cache_accept ? cache_data :
                          read_cycle ? memory_data : 36'b0;
        end
    end
endmodule
`default_nettype wire
