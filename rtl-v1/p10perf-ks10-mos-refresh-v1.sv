// Single-array MOS/refresh arbitration for the nominal T-clock model.
// Refresh gets the first available release boundary after its request.
// This is an explicit conservative arbitration choice, not a reconstruction
// of simultaneous requests at the original sub-clock resolution.
// No CPU stall is generated here: only new external memory grants wait.
// An admitted command, data phase or recovery is never interrupted.
`timescale 1ns/1ps
`default_nettype none
module p10perf_ks10_mos_refresh_v1 (
    input wire clk, reset, abort_cycle,
    input wire request, write_cycle, write_ready, corrected,
    input wire backing_ack,
    output wire backing_request, ack, grant, busy, command, release_cycle,
    output wire refresh_pending, refresh_active, refresh_done, refresh_error,
    output wire [6:0] refresh_row
);
    wire array_idle = !busy || release_cycle;

    p10perf_ks10_mos_port_v4 port (
        .clk(clk), .reset(reset), .abort_cycle(abort_cycle),
        .request(request), .write_cycle(write_cycle),
        .write_ready(write_ready), .corrected(corrected),
        .inhibit_grant(refresh_pending || refresh_active),
        .backing_ack(backing_ack), .backing_request(backing_request),
        .ack(ack), .grant(grant), .busy(busy),
        .command(command), .release_cycle(release_cycle));

    p10perf_ks10_refresh_v1 refresh (
        .clk(clk), .reset(reset), .array_idle(array_idle),
        .pending(refresh_pending), .active(refresh_active),
        .done(refresh_done), .error(refresh_error), .row(refresh_row));
endmodule
`default_nettype wire
