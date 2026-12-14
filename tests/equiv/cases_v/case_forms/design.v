// casez and casex, full_case, 'case' generate.
// 't == 3' breaks the combinational full_case's promise: a simulation holds, synthesis need not.
// sim: ignore filled
module picked #(parameter MODE = 0) (
    input [3:0] a,
    output y
);
    generate case (MODE)
        0: begin : first
            assign y = &a;
        end
        1, 2: begin : second
            assign y = |a;
        end
        default: begin : other
            assign y = ^a;
        end
    endcase endgenerate
endmodule

module case_forms (
    input clk,
    input [3:0] s,
    input [1:0] t,
    input [3:0] a, b, c,
    output reg [3:0] disjoint, ordered, either, filled, held,
    output y0, y1, y2, y3
);
    always @* begin
        disjoint = 0;
        casez (s)
            4'b1???: disjoint = a;
            4'b01??: disjoint = b;
            4'b001?, 4'b0001: disjoint = c;
            default: disjoint = 4'hF;
        endcase
        ordered = 0;
        casez (s)
            4'b1???: ordered = a;
            4'b?1??: ordered = b;
            4'b??1?: ordered = c;
        endcase
        either = 4'h5;
        casex (s)
            4'b1xxx: either = b;
            4'b01xx: either = c;
        endcase
    end

    always @* begin
        (* full_case *)
        case (t)
            0: filled = a;
            1: filled = b;
            2: filled = c;
        endcase
    end

    always @(posedge clk)
        (* full_case *)
        case (t)
            0: held <= a;
            1: held <= b;
        endcase

    picked u0 (.a(a), .y(y0));
    picked #(.MODE(1)) u1 (.a(a), .y(y1));
    picked #(.MODE(2)) u2 (.a(a), .y(y2));
    picked #(.MODE(7)) u3 (.a(a), .y(y3));
endmodule
