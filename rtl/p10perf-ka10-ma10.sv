// Nominal, single-port MA10 bus model; not a calibrated physical model.
// DEC-10-HIAA-D Table 1-1, sections 4.3-4.5 and figures 4-3/4-4:
// processor-visible ACK/read access 200/550 ns; 930 ns internal cycle.
// CMC T1-T4: 80+216+70 ns for the selected stack. T5-T7: 216+150 ns.
// DEC-10-HGAA-D Chart 1 uses the 1000 ns nominal CPU timing cycle.
// At 50 MHz, anchor T1 at the nominal ACK, quantize cumulative delays
// and retain a separate nominal bank turnaround after T7. The T1
// anchor and turnaround are approximations, not measured cable delays.
module ka10_ma10(
    input wire clk, reset, power,
    input wire request_cycle, read_request, write_request,
    input wire [17:0] address,
    input wire write_restart,
    input wire [0:35] write_bus,
    output wire address_ack, read_restart,
    output wire [0:35] read_bus,
    output reg [17:0] m_address,
    output reg m_read, m_write,
    output reg [35:0] m_writedata,
    input wire [35:0] m_readdata,
    input wire m_waitrequest
);
    localparam integer ACK_TICKS = 10;
    localparam integer READ_TICKS = 28;
    localparam integer PAUSE_TICKS = (200 + 80 + 216 + 70 + 19) / 20;
    localparam integer T6_TICKS = (216 + 19) / 20;
    localparam integer T7_TICKS = (216 + 150 + 19) / 20;
    localparam integer CYCLE_TICKS = 1000 / 20;
    localparam integer TURNAROUND_TICKS = CYCLE_TICKS - PAUSE_TICKS - T7_TICKS;
    localparam integer TAIL_TICKS = T7_TICKS + TURNAROUND_TICKS;
    reg active, read_cycle, write_cycle, restarted, tail_active;
    reg capture_write;
    reg [5:0] age, tail;
    reg [0:35] saved_word;
    // The following request can be accepted on the completion edge.
    // In particular, two ordinary core cycles occupy exactly 50 ticks
    // each, not 51 ticks because of a separate idle transition.
    wire complete = active && tail_active && tail == 0;
    wire accept = (!active || complete) && request_cycle && address[17:14] == 0;
    // Distinguish the internal CMC completion from bank availability.
    wire write_end = tail_active && tail == 6'(TAIL_TICKS-T6_TICKS);
    wire cycle_done = tail_active && tail == 6'(TURNAROUND_TICKS);
    // Data precedes the consuming read-restart edge by one clock.
    assign address_ack = active && age == 6'(ACK_TICKS-1);
    assign read_restart = active && read_cycle && age == 6'(READ_TICKS-1);
    assign read_bus = active && read_cycle &&
                      (age == 6'(READ_TICKS-2) ||
                       age == 6'(READ_TICKS-1)) ? saved_word : 36'b0;

    always @(posedge clk) begin
        if (reset || !power) begin
            active <= 0;
            read_cycle <= 0;
            write_cycle <= 0;
            restarted <= 0;
            tail_active <= 0;
            capture_write <= 0;
            age <= 0;
            tail <= 0;
            m_address <= 0;
            m_read <= 0;
            m_write <= 0;
            m_writedata <= 0;
            saved_word <= 0;
        end else begin
            if (m_read && !m_waitrequest) begin
                saved_word <= m_readdata;
                m_read <= 0;
            end
            if (m_write && !m_waitrequest)
                m_write <= 0;

            if (complete) begin
                if (m_write || m_read || capture_write)
                    $fatal(1, "MA10 backing RAM not ready at completion");
                active <= 0;
                tail_active <= 0;
            end
            if (accept) begin
                if (!(read_request || write_request))
                    $fatal(1, "MA10 empty cycle request");
                active <= 1;
                age <= 0;
                read_cycle <= read_request;
                write_cycle <= write_request;
                restarted <= 0;
                capture_write <= 0;
                tail_active <= 0;
                m_address <= address;
                m_read <= read_request;
            end else if (active && !complete) begin
                // Saturate while a read/modify/write cycle holds the bank.
                if (age < 6'(CYCLE_TICKS-1))
                    age <= age + 1'b1;
                if (write_cycle && write_restart && !restarted) begin
                    restarted <= 1;
                    capture_write <= 1;
                end
                // KA10 asserts its memory data pulse one clock after WR RS.
                if (capture_write) begin
                    m_writedata <= write_bus;
                    capture_write <= 0;
                end
                // T5 is enabled by PSE SYNC and, for writes, PROC RS.
                // A read-only cycle automatically restores its saved word.
                if (!tail_active && age >= 6'(PAUSE_TICKS-1) &&
                    (!write_cycle || restarted || write_restart)) begin
                    tail_active <= 1;
                    tail <= 6'(TAIL_TICKS-1);
                end else if (tail_active)
                    tail <= tail - 1'b1;
                // Commit the captured write at T6 (end of write current).
                // No other port can observe a destructive read before T7.
                if (write_end && write_cycle)
                    m_write <= 1;
                if (cycle_done && (m_write || m_read || capture_write))
                    $fatal(1, "MA10 backing RAM not ready at T7");
                if (read_cycle && age == 6'(READ_TICKS-2) && m_read)
                    $fatal(1, "MA10 read backing RAM not ready");
            end
        end
    end
endmodule
