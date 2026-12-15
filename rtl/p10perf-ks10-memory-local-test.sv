// Cache plus single outstanding main-memory transaction.
// The caller supplies a decoded, translated transaction on begin_cycle.
// Physical address, virtual identity and eligibility are captured together;
// a later translation or VMA change cannot misdirect a fill.
// AC references and I/O belong to the CPU, not this memory interface.
`timescale 1ns/1ps
`default_nettype none
module p10perf_ks10_memory_local_test (
    input wire clk,
    input wire reset,
    input wire begin_cycle,
    input wire consume,
    input wire abort_cycle,
    input wire [17:0] virtual_address,
    input wire [21:0] physical_address,
    input wire user_space,
    input wire read_cycle,
    input wire write_cycle,
    input wire write_test,
    input wire physical_cycle,
    input wire io_cycle,
    input wire paging_enabled,
    input wire console_enabled,
    input wire microcode_inhibit,
    input wire mapping_valid,
    input wire mapping_cacheable,
    input wire mapping_user,
    input wire lookup_fault,
    input wire write_ready,
    input wire [35:0] write_data,
    input wire memory_ack,
    input wire [35:0] memory_data,
    input wire sweep,
    input wire [7:0] sweep_offset,
    output wire memory_request,
    output wire [21:0] memory_address,
    output wire memory_read,
    output wire memory_write,
    output wire memory_test,
    output wire [35:0] memory_write_data,
    output wire ready,
    output wire [35:0] result,
    output wire cache_accept,
    output wire memory_complete,
    output wire cache_fill,
    output wire pending,
    output wire complete,
    output wire rejected
);
    // Requests outside the supported interface are rejected, not
    // silently translated into ordinary memory accesses.
    wire legal = !reset && !abort_cycle && !sweep &&
                 (!pending || (consume && ready)) &&
                 !io_cycle && !lookup_fault &&
                 (physical_cycle || virtual_address >= 18'o20) &&
                 !(read_cycle && write_cycle) &&
                 (read_cycle || write_cycle || write_test) &&
                 (physical_cycle || !paging_enabled ||
                  (mapping_valid && mapping_user == user_space));
    // Do not lose an outstanding transfer on an early consume or sweep.
    wire retire = consume && ready;
    wire sweep_allowed = sweep && !pending && !begin_cycle;
    assign rejected = (begin_cycle && !legal) ||
                      (consume && !ready && !abort_cycle && !reset) ||
                      (sweep && !sweep_allowed);

    reg [17:0] va;
    reg [21:0] pa;
    reg user_tag, rd, wr, test, phys;
    reg page_on, cache_on, inhibit, map_valid, map_cacheable, map_user;
    always @(posedge clk) begin
        if (!reset && !abort_cycle && begin_cycle && legal) begin
            va <= virtual_address;
            pa <= physical_address;
            user_tag <= user_space;
            rd <= read_cycle;
            wr <= write_cycle;
            test <= write_test;
            phys <= physical_cycle;
            page_on <= paging_enabled;
            cache_on <= console_enabled;
            inhibit <= microcode_inhibit;
            map_valid <= mapping_valid;
            map_cacheable <= mapping_cacheable;
            map_user <= mapping_user;
        end
    end

    wire hit;
    wire [35:0] cache_word, fill_word;
    // A rejected sweep cannot cancel or hide an outstanding transfer.
    wire request = pending;
    p10perf_ks10_transfer_local_test transfer (
        .clk(clk), .reset(reset), .begin_cycle(begin_cycle && legal),
        .consume(retire), .abort_cycle(abort_cycle),
        .request(request), .read_cycle(rd), .write_cycle(wr),
        .write_test(test), .write_ready(write_ready), .write_data(write_data),
        .cache_hit(hit), .cache_data(cache_word),
        .memory_ack(memory_ack), .memory_data(memory_data),
        .memory_request(memory_request), .ready(ready), .result(result),
        .cache_accept(cache_accept), .memory_complete(memory_complete),
        .cache_fill(cache_fill), .fill_data(fill_word),
        .pending(pending), .complete(complete));

    p10perf_ks10_cache cache (
        .clk(clk), .reset(reset), .lookup_address(va),
        .lookup_user(user_tag), .lookup_read(request && rd),
        .lookup_physical(phys), .lookup_io(1'b0),
        .paging_enabled(page_on), .console_enabled(cache_on),
        .microcode_inhibit(inhibit), .mapping_valid(map_valid),
        .mapping_cacheable(map_cacheable), .mapping_user(map_user),
        .lookup_fault(1'b0), .hit(hit), .read_word(cache_word),
        .transfer_complete(cache_fill), .transfer_address(va),
        .transfer_user(user_tag), .transfer_physical(phys),
        .transfer_word(fill_word), .sweep(sweep_allowed), .sweep_offset(sweep_offset));

    assign memory_address = pa;
    assign memory_read = memory_request && rd;
    assign memory_write = memory_request && wr;
    assign memory_test = memory_request && test;
    assign memory_write_data = write_data;
endmodule
`default_nettype wire
