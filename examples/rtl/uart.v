// UART 8N1 TX + RX Controller (synthesizable Verilog-2001)
module uart (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [15:0] baud_div,
    // Transmit interface
    input  wire [7:0]  tx_data,
    input  wire        tx_start,
    output reg         tx_busy,
    output reg         tx_serial,
    // Receive interface
    input  wire        rx_serial,
    output reg  [7:0]  rx_data,
    output reg         rx_valid,
    output reg         rx_frame_err
);
    // ---------------- Transmitter ----------------
    localparam TX_IDLE  = 2'd0;
    localparam TX_START = 2'd1;
    localparam TX_DATA  = 2'd2;
    localparam TX_STOP  = 2'd3;

    reg [1:0]  tx_state;
    reg [15:0] tx_cnt;
    reg [2:0]  tx_bit;
    reg [7:0]  tx_shift;

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            tx_state  <= TX_IDLE;
            tx_cnt    <= 16'd0;
            tx_bit    <= 3'd0;
            tx_shift  <= 8'd0;
            tx_busy   <= 1'b0;
            tx_serial <= 1'b1;
        end else begin
            case (tx_state)
                TX_IDLE: begin
                    tx_serial <= 1'b1;
                    tx_busy   <= 1'b0;
                    tx_cnt    <= 16'd0;
                    if (tx_start) begin
                        tx_shift  <= tx_data;
                        tx_busy   <= 1'b1;
                        tx_serial <= 1'b0;
                        tx_state  <= TX_START;
                    end
                end
                TX_START: begin
                    if (tx_cnt == baud_div) begin
                        tx_cnt    <= 16'd0;
                        tx_bit    <= 3'd0;
                        tx_serial <= tx_shift[0];
                        tx_state  <= TX_DATA;
                    end else begin
                        tx_cnt <= tx_cnt + 16'd1;
                    end
                end
                TX_DATA: begin
                    if (tx_cnt == baud_div) begin
                        tx_cnt <= 16'd0;
                        if (tx_bit == 3'd7) begin
                            tx_serial <= 1'b1;
                            tx_state  <= TX_STOP;
                        end else begin
                            tx_bit    <= tx_bit + 3'd1;
                            tx_shift  <= {1'b0, tx_shift[7:1]};
                            tx_serial <= tx_shift[1];
                        end
                    end else begin
                        tx_cnt <= tx_cnt + 16'd1;
                    end
                end
                TX_STOP: begin
                    if (tx_cnt == baud_div) begin
                        tx_cnt   <= 16'd0;
                        tx_busy  <= 1'b0;
                        tx_state <= TX_IDLE;
                    end else begin
                        tx_cnt <= tx_cnt + 16'd1;
                    end
                end
            endcase
        end
    end

    // ---------------- Receiver ----------------
    localparam RX_IDLE  = 2'd0;
    localparam RX_START = 2'd1;
    localparam RX_DATA  = 2'd2;
    localparam RX_STOP  = 2'd3;

    reg [1:0]  rx_state;
    reg [15:0] rx_cnt;
    reg [2:0]  rx_bit;
    reg [7:0]  rx_shift;
    reg        rx_sync0, rx_sync1;

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            rx_sync0 <= 1'b1;
            rx_sync1 <= 1'b1;
        end else begin
            rx_sync0 <= rx_serial;
            rx_sync1 <= rx_sync0;
        end
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            rx_state     <= RX_IDLE;
            rx_cnt       <= 16'd0;
            rx_bit       <= 3'd0;
            rx_shift     <= 8'd0;
            rx_data      <= 8'd0;
            rx_valid     <= 1'b0;
            rx_frame_err <= 1'b0;
        end else begin
            rx_valid     <= 1'b0;
            rx_frame_err <= 1'b0;
            case (rx_state)
                RX_IDLE: begin
                    rx_cnt <= 16'd0;
                    if (!rx_sync1) begin
                        rx_state <= RX_START;
                    end
                end
                RX_START: begin
                    if (rx_cnt == {1'b0, baud_div[15:1]}) begin
                        if (!rx_sync1) begin
                            rx_cnt   <= 16'd0;
                            rx_bit   <= 3'd0;
                            rx_state <= RX_DATA;
                        end else begin
                            rx_state <= RX_IDLE;
                        end
                    end else begin
                        rx_cnt <= rx_cnt + 16'd1;
                    end
                end
                RX_DATA: begin
                    if (rx_cnt == baud_div) begin
                        rx_cnt <= 16'd0;
                        rx_shift[rx_bit] <= rx_sync1;
                        if (rx_bit == 3'd7) begin
                            rx_state <= RX_STOP;
                        end else begin
                            rx_bit <= rx_bit + 3'd1;
                        end
                    end else begin
                        rx_cnt <= rx_cnt + 16'd1;
                    end
                end
                RX_STOP: begin
                    if (rx_cnt == baud_div) begin
                        rx_cnt <= 16'd0;
                        if (rx_sync1) begin
                            rx_data  <= rx_shift;
                            rx_valid <= 1'b1;
                        end else begin
                            rx_frame_err <= 1'b1;
                        end
                        rx_state <= RX_IDLE;
                    end else begin
                        rx_cnt <= rx_cnt + 16'd1;
                    end
                end
            endcase
        end
    end
endmodule
