// Bridge from the FPGA's held VMA/bus signals to a single outstanding
// memory transaction. This is a private simulation adapter. The caller
// supplies a pulse after the VMA cycle flags and translation are loaded.
`timescale 1ns/1ps
`default_nettype none
module p10perf_ks10_cpu_memory_abort_admission (
    input wire clk, reset,
    input wire cycle_loaded, consume_cycle, abort_cycle, wait_cycle,
    input wire raw_request,
    input wire [0:35] vma, bus_address,
    input wire [0:3] page_flags,
    input wire paging_enabled, cache_enabled,
    input wire [0:35] write_data, memory_data,
    input wire memory_ack, nxm,
    input wire sweep,
    input wire [7:0] sweep_offset,
    output wire request,
    output wire [0:35] address, data,
    output wire stall,
    output wire cache_accept, memory_complete, cache_fill, rejected
);
    wire io = bus_address[10] || bus_address[11] || bus_address[12];
    wire memory_cycle = raw_request && !io;
    wire abort_mem = abort_cycle || nxm;
    // The VMA capture pulse can coincide with a timer/PI abort.
    // Cancel before admission, rather than present an illegal new
    // transaction to the memory wrapper. Existing pending transfers
    // still receive abort_mem and cannot fill or acknowledge.
    wire start = cycle_loaded && memory_cycle && !reset && !abort_mem;
    wire ready, pending, mem_req, mem_read, mem_write, mem_test;
    wire [21:0] pa;
    wire [35:0] result;
    reg [0:13] captured_flags;
    always @(posedge clk)
        if (reset)
            captured_flags <= 0;
        else if (start && !rejected)
            captured_flags <= bus_address[0:13];
    // A held request may remain after retirement; only a new decoded
    // cycle can start another transaction.
    // The old response remains available until the consuming edge.
    wire consume = pending && consume_cycle && !abort_mem;
    p10perf_ks10_memory memory (
        .clk(clk), .reset(reset), .begin_cycle(start),
        .consume(consume), .abort_cycle(abort_mem),
        .virtual_address(vma[18:35]), .physical_address(bus_address[14:35]),
        .user_space(vma[0]), .read_cycle(vma[3]), .write_cycle(vma[5]),
        .write_test(vma[4]), .physical_cycle(vma[8]), .io_cycle(io),
        .paging_enabled(paging_enabled), .console_enabled(cache_enabled),
        .microcode_inhibit(vma[7]), .mapping_valid(page_flags[0]),
        .mapping_cacheable(page_flags[2]), .mapping_user(page_flags[3]),
        .lookup_fault(1'b0),
        .write_ready(wait_cycle), .write_data(write_data),
        .memory_ack(memory_ack && !io), .memory_data(memory_data),
        .sweep(sweep), .sweep_offset(sweep_offset),
        .memory_request(mem_req), .memory_address(pa),
        .memory_read(mem_read), .memory_write(mem_write), .memory_test(mem_test),
        .memory_write_data(), .ready(ready), .result(result),
        .cache_accept(cache_accept), .memory_complete(memory_complete),
        .cache_fill(cache_fill), .pending(pending), .complete(),
        .rejected(rejected));
    // Keep bus flags consistent with the accepted operation. Physical
    // address is the captured translated address, not the current VMA.
    // Arbitration may reserve the port on the metadata capture edge.
    // Only stores can bypass the registered cache lookup: they always
    // write through. Reuse the memory wrapper's legality decision and
    // the original BUS decoder's permission-qualified raw_request.
    // No command or data is sent until the captured transaction exists.
    wire early_write = start && !pending && !rejected &&
                       !reset && !abort_mem && vma[5] && !vma[3];
    assign request = io ? raw_request : (mem_req || early_write);
    assign address = io || !pending ? bus_address :
                     {captured_flags[0:2], mem_read, mem_test, mem_write,
                      captured_flags[6:13], pa};
    assign data = io ? memory_data : result;
    // Stop only for the initial capture or an unready result at a wait.
    // No stall for a write whose data is not needed until MEM WRITE.
    assign stall = !reset && !nxm && !abort_cycle && !io &&
                   (start || (pending && wait_cycle && !ready));
endmodule
`default_nettype wire
