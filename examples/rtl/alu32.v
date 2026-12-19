// 32-bit Registered ALU (synthesizable Verilog-2001)
// op: 000=ADD, 001=SUB, 010=AND, 011=OR, 100=XOR, 101=SLT, 110=SLL, 111=SRL
module alu32 (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [31:0] a,
    input  wire [31:0] b,
    input  wire [2:0]  op,
    output reg  [31:0] result,
    output reg         zero,
    output reg         carry,
    output reg         overflow
);
    wire [32:0] add_ext = {1'b0, a} + {1'b0, b};
    wire [32:0] sub_ext = {1'b0, a} - {1'b0, b};
    wire        slt_bit = ($signed(a) < $signed(b)) ? 1'b1 : 1'b0;

    reg [31:0] next_res;
    reg        next_carry;
    reg        next_ovf;

    always @(*) begin
        next_res   = 32'd0;
        next_carry = 1'b0;
        next_ovf   = 1'b0;
        case (op)
            3'b000: begin
                next_res   = add_ext[31:0];
                next_carry = add_ext[32];
                next_ovf   = (~(a[31] ^ b[31])) & (a[31] ^ next_res[31]);
            end
            3'b001: begin
                next_res   = sub_ext[31:0];
                next_carry = ~sub_ext[32];
                next_ovf   = (a[31] ^ b[31]) & (a[31] ^ next_res[31]);
            end
            3'b010: next_res = a & b;
            3'b011: next_res = a | b;
            3'b100: next_res = a ^ b;
            3'b101: next_res = {31'd0, slt_bit};
            3'b110: next_res = a << b[4:0];
            3'b111: next_res = a >> b[4:0];
            default: next_res = 32'd0;
        endcase
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            result   <= 32'd0;
            zero     <= 1'b1;
            carry    <= 1'b0;
            overflow <= 1'b0;
        end else begin
            result   <= next_res;
            zero     <= (next_res == 32'd0);
            carry    <= next_carry;
            overflow <= next_ovf;
        end
    end
endmodule
