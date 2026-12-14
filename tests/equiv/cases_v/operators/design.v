// Operators and Verilog's width and sign rules, all combinational.
module operators #(parameter WIDTH = 8) (
    input [WIDTH-1:0] a,
    input [WIDTH-1:0] b,
    input [3:0] nibble,
    input signed [7:0] sa,
    input signed [7:0] sb,
    input bit_in,
    output [WIDTH-1:0] sum, diff,
    output [WIDTH:0] wide_sum,
    output [15:0] product,
    output signed [15:0] signed_product,
    output [7:0] mixed,
    output [WIDTH-1:0] bits,
    output less, less_signed, less_mixed, same,
    output any, all, odd, none,
    output [7:0] left, right, arith,
    output [11:0] joined,
    output [7:0] repeated,
    output [7:0] chosen,
    output [3:0] part,
    output one_bit,
    output logic_result,
    output [8:0] extended,
    output [7:0] negated
);
    assign sum = a + b;
    assign diff = a - b - 1;
    assign wide_sum = a + b;
    assign product = a * nibble;
    assign signed_product = sa * sb;
    assign mixed = sa + nibble;
    assign bits = (a & b) | (a ^ ~b);
    assign less = a < b;
    assign less_signed = sa < sb;
    assign less_mixed = sa < nibble;
    assign same = a == b;
    assign any = |a;
    assign all = &nibble;
    assign odd = ^a;
    assign none = ~|b;
    assign left = a << nibble[2:0];
    assign right = (a >> 3) ^ b;
    assign arith = sa >>> nibble[2:0];
    assign joined = {nibble, ~a};
    assign repeated = {8{bit_in}} & a;
    assign chosen = bit_in ? a : nibble;
    assign part = ~a[5:2];
    assign one_bit = a[nibble[2:0]];
    assign logic_result = (b && !bit_in) || (nibble > 4'd7);
    assign extended = sa;
    assign negated = -a;
endmodule
