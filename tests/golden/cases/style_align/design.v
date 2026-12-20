module add #(parameter W = 4) (input wire [W-1:0] a, output wire [W-1:0] y);
    assign y = a + 1'b1;
endmodule

module m #(parameter WIDTH = 4, parameter D = 2) (
    input wire clk,
    input wire [WIDTH-1:0] data_in,
    output reg [WIDTH-1:0] q
);
    localparam HALF = 2;
    wire [WIDTH-1:0] next_value;
    reg q_old;
    add #(.W(WIDTH)) u (.a(data_in), .y(next_value));
    always @(posedge clk) begin
        q <= next_value;
        q_old <= data_in[HALF];
    end
endmodule
