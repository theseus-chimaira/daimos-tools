// KS10 cache data and directory model.
// DEC EK-0KS10-TM-002 (Sep 1979), sections 5.5.3, 5.6.1, 5.6.4.
// This module models successful transfers, not the physical bus sequencer.
// An integration adapter must supply one completion pulse per successful
// main-memory read/write, and the original virtual address of that transfer.
`timescale 1ns/1ps
`default_nettype none
module p10perf_ks10_cache_v1 (
    input  wire clk,
    input  wire reset,
    // Address and context at the memory lookup (not the translated address).
    input  wire [17:0] lookup_address,
    input  wire lookup_user,
    input  wire lookup_read,
    input  wire lookup_physical,
    input  wire lookup_io,
    input  wire paging_enabled,
    input  wire console_enabled,
    input  wire microcode_inhibit,
    input  wire mapping_valid,
    input  wire mapping_cacheable,
    input  wire mapping_user,
    input  wire lookup_fault,
    output wire hit,
    output wire [35:0] read_word,

    // The memory subsystem, not the lookup, commits successful transfers.
    // Includes cache-disabled, inhibited and noncacheable main-memory cycles.
    // AC references, write tests, I/O, aborted cycles and hits do not fill.
    input  wire transfer_complete,
    input  wire [17:0] transfer_address,
    input  wire transfer_user,
    input  wire transfer_physical,
    input  wire [35:0] transfer_word,

    // A microcode cache sweep invalidates both banks at the selected offset.
    // The full sweep visits all 256 offsets. Tag/data contents are irrelevant
    // once the corresponding valid bit is cleared.
    input  wire sweep,
    input  wire [7:0] sweep_offset
);
    // VMA 27--35 select one of 512 words; VMA 18--26 and VMA USER
    // identify the virtual page and space. No physical-page tag or ASID.
    // Directory parity and diagnostic fault injection are outside this model.
    reg [9:0] tags [0:511];
    reg [35:0] data [0:511];
    reg [511:0] valid;
    wire [8:0] lookup_index = lookup_address[8:0];
    wire [8:0] transfer_index = transfer_address[8:0];

    assign hit = !reset && lookup_read && !lookup_physical && !lookup_io &&
                 lookup_address >= 18'o20 &&
                 paging_enabled && console_enabled && !microcode_inhibit &&
                 mapping_valid && mapping_cacheable &&
                 mapping_user == lookup_user && !lookup_fault &&
                 valid[lookup_index] &&
                 tags[lookup_index] == {lookup_user, lookup_address[17:9]};

    // Never expose stale data as a valid result on a miss.
    assign read_word = hit ? data[lookup_index] : 36'b0;

    always @(posedge clk) begin
        if (reset) begin
            // Simulator initialization, not a timed historical sweep.
            valid <= 512'b0;
        end else if (sweep) begin
            // Sweep operations are exclusive with completed bus transfers.
            valid[{1'b0, sweep_offset}] <= 1'b0;
            valid[{1'b1, sweep_offset}] <= 1'b0;
        end else if (transfer_complete) begin
            tags[transfer_index] <= {transfer_user, transfer_address[17:9]};
            data[transfer_index] <= transfer_word;
            // Physical transfers occupy the slot but cannot subsequently hit.
            valid[transfer_index] <= !transfer_physical;
        end
    end
endmodule
`default_nettype wire
