// 16-bit Synchronous Loadable Up/Down Counter (synthesizable Verilog-2001)
module counter (
    input  wire        clk,
    input  wire        rst_n,
    input  wire        en,
    input  wire        load,
    input  wire        up_down, // 1 = increment, 0 = decrement
    input  wire [15:0] data_in,
    output reg  [15:0] count,
    output wire        tc
);
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            count <= 16'd0;
        end else if (load) begin
            count <= data_in;
        end else if (en) begin
            if (up_down)
                count <= count + 16'd1;
            else
                count <= count - 16'd1;
        end
    end

    assign tc = up_down ? (count == 16'hFFFF) : (count == 16'h0000);
endmodule
