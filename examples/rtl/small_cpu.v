// Hierarchical 8-bit Accumulator / RISC-like CPU (synthesizable Verilog-2001)
// Submodules: cpu_pc, cpu_ctrl, cpu_regfile, cpu_alu
// Instruction format: [15:12] opcode, [11:10] reg_idx, [7:0] imm/addr
// Opcodes:
//   0x0: NOP    0x1: LDI    0x2: LD     0x3: ST
//   0x4: ADD    0x5: SUB    0x6: AND    0x7: OR
//   0x8: XOR    0x9: SHL    0xA: JZ     0xB: JMP
//   0xF: HALT

module cpu_pc (
    input  wire       clk,
    input  wire       rst_n,
    input  wire       en,
    input  wire       branch,
    input  wire [7:0] branch_addr,
    output reg  [7:0] pc
);
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n)
            pc <= 8'd0;
        else if (en) begin
            if (branch)
                pc <= branch_addr;
            else
                pc <= pc + 8'd1;
        end
    end
endmodule

module cpu_regfile (
    input  wire       clk,
    input  wire       rst_n,
    input  wire       we_acc,
    input  wire [7:0] acc_in,
    input  wire       we_rf,
    input  wire [1:0] addr,
    input  wire [7:0] data_in,
    output reg  [7:0] acc,
    output wire [7:0] rf_out
);
    reg [7:0] r0, r1, r2, r3;

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            acc <= 8'd0;
            r0  <= 8'd0;
            r1  <= 8'd0;
            r2  <= 8'd0;
            r3  <= 8'd0;
        end else begin
            if (we_acc) acc <= acc_in;
            if (we_rf) begin
                case (addr)
                    2'd0: r0 <= data_in;
                    2'd1: r1 <= data_in;
                    2'd2: r2 <= data_in;
                    2'd3: r3 <= data_in;
                endcase
            end
        end
    end

    assign rf_out = (addr == 2'd0) ? r0 :
                    (addr == 2'd1) ? r1 :
                    (addr == 2'd2) ? r2 : r3;
endmodule

module cpu_alu (
    input  wire [7:0] a,
    input  wire [7:0] b,
    input  wire [2:0] alu_op,
    output reg  [7:0] y,
    output wire       zero,
    output reg        carry
);
    wire [8:0] add_s = {1'b0, a} + {1'b0, b};
    wire [8:0] sub_s = {1'b0, a} - {1'b0, b};

    always @(*) begin
        y     = 8'd0;
        carry = 1'b0;
        case (alu_op)
            3'd0: begin y = add_s[7:0]; carry = add_s[8]; end
            3'd1: begin y = sub_s[7:0]; carry = ~sub_s[8]; end
            3'd2: y = a & b;
            3'd3: y = a | b;
            3'd4: y = a ^ b;
            3'd5: begin y = {a[6:0], 1'b0}; carry = a[7]; end
            3'd6: y = b; // pass-through for LDI/LD
            default: y = a;
        endcase
    end

    assign zero = (y == 8'd0);
endmodule

module cpu_ctrl (
    input  wire [3:0] opcode,
    input  wire       acc_zero,
    output reg        we_acc,
    output reg        we_rf,
    output reg        use_imm,
    output reg        branch,
    output reg  [2:0] alu_op,
    output reg        halted
);
    always @(*) begin
        we_acc  = 1'b0;
        we_rf   = 1'b0;
        use_imm = 1'b0;
        branch  = 1'b0;
        alu_op  = 3'd6;
        halted  = 1'b0;
        case (opcode)
            4'h1: begin we_acc = 1'b1; use_imm = 1'b1; alu_op = 3'd6; end // LDI
            4'h2: begin we_acc = 1'b1; use_imm = 1'b0; alu_op = 3'd6; end // LD
            4'h3: begin we_rf  = 1'b1; end                                // ST
            4'h4: begin we_acc = 1'b1; alu_op = 3'd0; end                 // ADD
            4'h5: begin we_acc = 1'b1; alu_op = 3'd1; end                 // SUB
            4'h6: begin we_acc = 1'b1; alu_op = 3'd2; end                 // AND
            4'h7: begin we_acc = 1'b1; alu_op = 3'd3; end                 // OR
            4'h8: begin we_acc = 1'b1; alu_op = 3'd4; end                 // XOR
            4'h9: begin we_acc = 1'b1; alu_op = 3'd5; end                 // SHL
            4'hA: begin branch = acc_zero; end                            // JZ
            4'hB: begin branch = 1'b1; end                                // JMP
            4'hF: begin halted = 1'b1; end                                // HALT
            default: ;
        endcase
    end
endmodule

module small_cpu (
    input  wire        clk,
    input  wire        rst_n,
    input  wire        ext_en,
    input  wire [15:0] instr_in,
    output wire [7:0]  pc_out,
    output wire [7:0]  acc_out,
    output wire        carry_out,
    output wire        halted
);
    wire [3:0] opcode   = instr_in[15:12];
    wire [1:0] reg_idx  = instr_in[11:10];
    wire [7:0] imm_addr = instr_in[7:0];

    wire       we_acc, we_rf, use_imm, branch, ctrl_halt;
    wire [2:0] alu_op;
    wire [7:0] acc, rf_val, alu_y;
    wire       alu_zero, alu_carry;
    wire       acc_zero = (acc == 8'd0);

    wire [7:0] alu_b = use_imm ? imm_addr : rf_val;

    cpu_pc u_pc (
        .clk(clk),
        .rst_n(rst_n),
        .en(ext_en & ~ctrl_halt),
        .branch(branch),
        .branch_addr(imm_addr),
        .pc(pc_out)
    );

    cpu_ctrl u_ctrl (
        .opcode(opcode),
        .acc_zero(acc_zero),
        .we_acc(we_acc),
        .we_rf(we_rf),
        .use_imm(use_imm),
        .branch(branch),
        .alu_op(alu_op),
        .halted(ctrl_halt)
    );

    cpu_regfile u_regfile (
        .clk(clk),
        .rst_n(rst_n),
        .we_acc(we_acc & ext_en),
        .acc_in(alu_y),
        .we_rf(we_rf & ext_en),
        .addr(reg_idx),
        .data_in(acc),
        .acc(acc),
        .rf_out(rf_val)
    );

    cpu_alu u_alu (
        .a(acc),
        .b(alu_b),
        .alu_op(alu_op),
        .y(alu_y),
        .zero(alu_zero),
        .carry(alu_carry)
    );

    assign acc_out   = acc;
    assign carry_out = alu_carry;
    assign halted    = ctrl_halt;
endmodule
