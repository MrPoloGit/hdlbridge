// Literals widened or cut by a parameter: by zeros, by sign, and past 32 bits.
module sized #(parameter W = 4) (
    input s,
    input [W-1:0] v,
    output [W-1:0] one, ones, chosen, flipped, raised,
    output signed [W-1:0] lowered, minus, wide
);
    wire signed [W-1:0] held;
    assign held = v;
    assign one = 1'b1;
    assign ones = 4'b1111;
    assign chosen = s ? v : 'd5;
    assign flipped = v ^ 4'b1010;
    assign raised = v + 3'b110;
    assign lowered = held + 3'sb111;
    assign minus = 3'sb101;
    assign wide = held + 34'sh3_0000_0005;
endmodule

module literals (
    input s,
    input [39:0] v,
    output [3:0] one_4, ones_4, chosen_4, flipped_4, raised_4, lowered_4, minus_4, wide_4,
    output [2:0] one_3, ones_3, chosen_3, flipped_3, raised_3, lowered_3, minus_3, wide_3,
    output [39:0] one_40, ones_40, chosen_40, flipped_40, raised_40, lowered_40, minus_40, wide_40
);
    sized narrow (.s(s), .v(v[3:0]), .one(one_4), .ones(ones_4), .chosen(chosen_4),
                  .flipped(flipped_4), .raised(raised_4), .lowered(lowered_4), .minus(minus_4),
                  .wide(wide_4));
    sized #(.W(3)) tiny (.s(s), .v(v[2:0]), .one(one_3), .ones(ones_3), .chosen(chosen_3),
                         .flipped(flipped_3), .raised(raised_3), .lowered(lowered_3),
                         .minus(minus_3), .wide(wide_3));
    sized #(.W(40)) broad (.s(s), .v(v), .one(one_40), .ones(ones_40), .chosen(chosen_40),
                           .flipped(flipped_40), .raised(raised_40), .lowered(lowered_40),
                           .minus(minus_40), .wide(wide_40));
endmodule
