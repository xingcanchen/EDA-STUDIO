// 8-bit Carry-Lookahead Adder (synthesizable Verilog-2001)
module adder8 (
    input  wire [7:0] a,
    input  wire [7:0] b,
    input  wire       cin,
    output wire [7:0] sum,
    output wire       cout
);
    wire [7:0] p;
    wire [7:0] g;
    wire [8:0] c;

    assign p = a ^ b;
    assign g = a & b;
    assign c[0] = cin;

    // Two-level 4-bit CLA group lookahead
    wire g0_3, p0_3;
    assign c[1] = g[0] | (p[0] & c[0]);
    assign c[2] = g[1] | (p[1] & g[0]) | (p[1] & p[0] & c[0]);
    assign c[3] = g[2] | (p[2] & g[1]) | (p[2] & p[1] & g[0]) | (p[2] & p[1] & p[0] & c[0]);
    assign p0_3 = p[3] & p[2] & p[1] & p[0];
    assign g0_3 = g[3] | (p[3] & g[2]) | (p[3] & p[2] & g[1]) | (p[3] & p[2] & p[1] & g[0]);
    assign c[4] = g0_3 | (p0_3 & c[0]);

    wire g4_7, p4_7;
    assign c[5] = g[4] | (p[4] & c[4]);
    assign c[6] = g[5] | (p[5] & g[4]) | (p[5] & p[4] & c[4]);
    assign c[7] = g[6] | (p[6] & g[5]) | (p[6] & p[5] & g[4]) | (p[6] & p[5] & p[4] & c[4]);
    assign p4_7 = p[7] & p[6] & p[5] & p[4];
    assign g4_7 = g[7] | (p[7] & g[6]) | (p[7] & p[6] & g[5]) | (p[7] & p[6] & p[5] & g[4]);
    assign c[8] = g4_7 | (p4_7 & c[4]);

    assign sum  = p ^ c[7:0];
    assign cout = c[8];
endmodule
