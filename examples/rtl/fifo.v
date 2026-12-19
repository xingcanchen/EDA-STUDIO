// 16-Deep x 8-Bit Synchronous FIFO (synthesizable Verilog-2001)
module fifo (
    input  wire       clk,
    input  wire       rst_n,
    input  wire       wr_en,
    input  wire       rd_en,
    input  wire [7:0] wr_data,
    output reg  [7:0] rd_data,
    output wire       full,
    output wire       empty,
    output wire       almost_full,
    output reg  [4:0] count
);
    reg [7:0] mem [0:15];
    reg [3:0] wr_ptr;
    reg [3:0] rd_ptr;

    wire do_write = wr_en & (~full | rd_en);
    wire do_read  = rd_en & (~empty);

    assign full        = (count == 5'd16);
    assign empty       = (count == 5'd0);
    assign almost_full = (count >= 5'd14);

    integer i;
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            wr_ptr  <= 4'd0;
            rd_ptr  <= 4'd0;
            count   <= 5'd0;
            rd_data <= 8'd0;
            for (i = 0; i < 16; i = i + 1) begin
                mem[i] <= 8'd0;
            end
        end else begin
            if (do_write) begin
                mem[wr_ptr] <= wr_data;
                wr_ptr      <= wr_ptr + 4'd1;
            end
            if (do_read) begin
                rd_data <= mem[rd_ptr];
                rd_ptr  <= rd_ptr + 4'd1;
            end
            case ({do_write, do_read})
                2'b10: count <= count + 5'd1;
                2'b01: count <= count - 5'd1;
                default: count <= count;
            endcase
        end
    end
endmodule
