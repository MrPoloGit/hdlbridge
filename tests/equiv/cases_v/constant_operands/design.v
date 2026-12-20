// Operators over constants alone, where the output's types can't come from anything else.
module constant_operands (
    input f,
    input [2:0] a,
    input [1:0] s,
    output y0,
    output y1,
    output y2,
    output y3,
    output reg y4,
    output [2:0] z0,
    output reg [2:0] z1,
    output reg first,
    output reg second
);
    assign y0 = |(3'b111 ~^ 3'b001) ^ f;
    assign y1 = |(f ? 3'd1 : 3'd2);
    assign y2 = (3'd5 ^ 3'd1) == (3'd2 & a);
    assign y3 = |(~(3'd1 ^ 3'd2)) && a[0];
    assign z0 = ~(3'd1 & 3'd3) ^ a;

    always @* begin
        if (|(3'd1 ^ 3'd3))
            y4 = f;
        else
            y4 = a[1];
    end

    always @* begin
        case (3'd1 ^ 3'd2)
            3'd3: z1 = a;
            default: z1 = 3'd0;
        endcase
    end

    always @* begin
        case (1'b1)
            s[0]: first = a[2];
            default: first = f;
        endcase
    end

    always @* begin
        case ({1'b0, 1'b1})
            2'd1: second = s[1];
            default: second = 1'b0;
        endcase
    end
endmodule
