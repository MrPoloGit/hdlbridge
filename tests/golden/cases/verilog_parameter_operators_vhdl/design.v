// Parameter arithmetic means what it did: '&&' and '!' are not '&' and '~', '>>' fills with zeros,
// a generic sized by another follows it, and an entity's default may need a helper.
module sized #(
    parameter W = 8,
    parameter [W-1:0] Init = 0,
    parameter integer A = 2,
    parameter integer B = 1,
    parameter integer Both = A && B,
    parameter integer Neither = !A,
    parameter integer Shifted = (-A) >> 28,
    parameter integer Bits = (A << 2) | (B & 3) ^ ~A,
    parameter integer Depth = $clog2(W)
) (
    output [W-1:0] q_o,
    output [31:0]  math_o
);
    assign q_o = Init;
    assign math_o = Both + Neither + Shifted + Bits + Depth;
endmodule

module parameter_operators (
    output [15:0] q_o,
    output [31:0] math_o
);
    sized #(.W(16), .Init(16'hbeef)) u_sized (.q_o(q_o), .math_o(math_o));
endmodule
