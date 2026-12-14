// casez, casex, one-hot 'case (1'b1)' and repeated items all pick the first match.
module matching (
    input [3:0] request,
    input a, b, c,
    output reg [1:0] winner,
    output reg [3:0] hot,
    output reg [1:0] kind,
    output reg [1:0] first
);
    always @* begin
        casez (request)
            4'b???1: winner = 2'd0;
            4'b??1?: winner = 2'd1;
            4'b?1??: winner = 2'd2;
            default: winner = 2'd3;
        endcase
    end

    always @* begin
        hot = 4'b0000;
        case (1'b1)
            a: hot[0] = 1'b1;
            b: hot[1] = 1'b1;
            c: hot[2] = 1'b1;
            default: hot[3] = 1'b1;
        endcase
    end

    always @* begin
        kind = 2'b00;
        casex (request)
            4'b1xxx: kind = 2'b11;
            4'b01xx, 4'b001x: kind = 2'b10;
        endcase
    end

    always @*
        case (request[1:0])
            2'b00: first = 2'd0;
            2'b01: first = 2'd1;
            2'b01: first = 2'd2;
            default: first = 2'd3;
        endcase
endmodule
