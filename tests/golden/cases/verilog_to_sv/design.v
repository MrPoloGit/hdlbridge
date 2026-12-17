// Verilog that reads differently in SystemVerilog.
module pad(inout wire io, input wire oe, output wire q);
    assign io = oe ? 1'b0 : 1'bz;
    assign q = io;
endmodule

module upgrade(
    input wire clk,
    input wire signed [7:0] ref,  // a name SystemVerilog reserves
    input wire [2:0] n,
    input wire en,
    output reg bit = 1'b1,
    output wire [7:0] logical, arithmetic,
    output wire below,
    output reg [3:0] q,
    output wire p
);
    reg [3:0] rom [0:3];
    wire line;
    integer i;
    reg [3:0] mirrored;

    initial rom[1] = 4'd5;

    assign logical = ref >> n;
    assign arithmetic = ref >>> n;
    assign below = ref < -1;

    always @* for (i = 0; i < 4; i = i + 1) mirrored[i] = ref[3 - i];

    always @(posedge clk) begin
        if (en) rom[n[1:0]] <= mirrored;
        q <= rom[n[1:0]];
        bit <= ~bit;
    end

    pad u_pad(.io(line), .oe(en), .q(p));
endmodule
