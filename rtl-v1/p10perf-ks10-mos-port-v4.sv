// Nominal T-edge model, DEC TM-002 figures 5-27 and 5-28.
// Grant precedes command by one tick. Read response is five ticks
// after command (six with ECC). Earliest write data is one tick
// after command; the illustrated release is three ticks after data.
// Applying that last interval to late data is an experimental
// extrapolation, not a verified gate-level model.
// Single outstanding CPU transaction; no DMA or RPW.
`timescale 1ns/1ps
`default_nettype none
module p10perf_ks10_mos_port_v4 (
    input wire clk, reset, abort_cycle,
    input wire request, write_cycle, write_ready, corrected,
    input wire inhibit_grant,
    input wire backing_ack,
    output wire backing_request, ack,
    output wire grant, busy,
    output wire command, release_cycle
);
    localparam [2:0] IDLE=0, COMMAND=1, DATA=2, RECOVERY=3;
    reg [2:0] state;
    reg writing, ecc;
    reg [2:0] remaining;
    wire live = !reset && !abort_cycle && request;
    // The release boundary can also be the next arbitration boundary.
    // Grant is not transmission of the new command.
    assign release_cycle = !reset &&
        ((state==RECOVERY && remaining==1) ||
         (state==DATA && !writing && ack));
    // Inhibition affects arbitration only, never an admitted transfer.
    assign grant = live && !inhibit_grant &&
        (state==IDLE || (state==RECOVERY && remaining==1));
    assign command = live && state==COMMAND;
    assign busy = state!=IDLE;
    assign backing_request = live && state==DATA &&
        (writing ? write_ready : remaining==1);
    assign ack = backing_request && backing_ack;

    always @(posedge clk) begin
        if (reset) begin
            state <= IDLE;
            writing <= 0;
            ecc <= 0;
            remaining <= 0;
        end else if (grant) begin
            state <= COMMAND;
            writing <= write_cycle;
            ecc <= corrected;
            remaining <= 0;
        end else case (state)
            COMMAND: begin
                if (!live) state <= IDLE;
                else begin
                    state <= DATA;
                    remaining <= writing ? 3'd4 : (ecc ? 3'd6 : 3'd5);
                end
            end
            DATA: begin
                if (!live) begin
                    // A cancelled read/write must not transfer data.
                    // Preserve minimum array occupancy after command.
                    state <= remaining>1 ? RECOVERY : IDLE;
                    remaining <= remaining>1 ? remaining-1'b1 : 3'd0;
                end else if (ack) begin
                    state <= writing ? RECOVERY : IDLE;
                    remaining <= writing ? 3'd3 : 3'd0;
                end else if (remaining>1)
                    remaining <= remaining-1'b1;
            end
            RECOVERY: begin
                if (remaining==1) begin
                    state <= IDLE;
                    remaining <= 0;
                end else remaining <= remaining-1'b1;
            end
            default: begin state <= IDLE; remaining <= 0; end
        endcase
    end
endmodule
`default_nettype wire
