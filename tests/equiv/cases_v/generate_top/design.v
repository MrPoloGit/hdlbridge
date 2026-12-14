// generate: loops and parameter choices stay VHDL generate statements.
module bit_cell (input clk, input d, output reg q);
    always @(posedge clk) q <= d;
endmodule

module shifter #(parameter STAGES = 3, parameter INVERT = 0, parameter MODE = 1) (
    input clk,
    input din,
    input [3:0] a,
    input [3:0] b,
    output dout,
    output [3:0] mixed,
    output [3:0] selected
);
    wire [STAGES:0] chain;
    assign chain[0] = din;
    assign dout = chain[STAGES];

    genvar g;
    generate
        for (g = 0; g < STAGES; g = g + 1) begin : stage
            if (INVERT) begin : inv
                wire n;
                assign n = ~chain[g];
                bit_cell u (.clk(clk), .d(n), .q(chain[g+1]));
            end else begin
                bit_cell u (.clk(clk), .d(chain[g]), .q(chain[g+1]));
            end
        end
    endgenerate

    for (g = 0; g < 4; g = g + 1) begin : lanes
        assign mixed[g] = a[g] ^ b[3 - g];
    end

    generate
        if (MODE == 0) begin : m0
            assign selected = a & b;
        end else if (MODE == 1) begin : m1
            reg [3:0] held;
            always @(posedge clk) held <= a | b;
            assign selected = held;
        end else begin : m2
            assign selected = a + b;
        end
    endgenerate
endmodule

module generate_top (
    input clk,
    input din,
    input [3:0] a,
    input [3:0] b,
    output plain_out, inverted_out, long_out,
    output [3:0] mixed, plain_sel, and_sel, sum_sel
);
    shifter u_plain (clk, din, a, b, plain_out, mixed, plain_sel);
    shifter #(.STAGES(2), .INVERT(1), .MODE(0)) u_inv (.clk(clk), .din(din), .a(a), .b(b),
                                                       .dout(inverted_out), .mixed(),
                                                       .selected(and_sel));
    shifter #(.STAGES(5), .MODE(2)) u_long (.clk(clk), .din(din), .a(a), .b(b), .dout(long_out),
                                            .mixed(), .selected(sum_sel));
endmodule
