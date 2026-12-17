// Operators whose result depends on which operands are signed.
module signedness(
    input wire signed [5:0] s,
    input wire signed [3:0] t,
    input wire [5:0] u,
    input wire [3:0] v,
    input wire [2:0] n,
    output wire [5:0] shift_log, shift_ari, shift_cast_ari, shift_uncast, shift_sum,
    output wire [9:0] wide_log, wide_ari, wide_uncast, wide_cast, wide_mixed, wide_signed,
    output wire signed [9:0] wide_shift_signed, wide_shift_log,
    output wire [9:0] sum_signed, sum_mixed, neg, inv, pick_signed, pick_mixed,
    output wire [7:0] product_signed, product_mixed,
    output wire [11:0] flags, unsigned_flags, literal_flags,
    output wire [5:0] quotient, remainder, quotient_cast, quotient_uncast, quotient_literal,
    output wire signed [9:0] literal_sum, literal_product,
    output wire [5:0] isolated_sum, isolated_pick, isolated_quotient,
    output wire isolated_less
);
    // right shifts: '>>' fills with zeros, '>>>' copies the sign of a signed operand
    assign shift_log = s >> n;
    assign shift_ari = s >>> n;
    assign shift_cast_ari = $signed(u) >>> n;
    assign shift_uncast = $unsigned(s) >>> (n ^ 3'd5);
    assign shift_sum = (s + u) >>> 1;

    // the same, extended to a wider target first
    assign wide_log = s >> n;
    assign wide_ari = s >>> n;
    assign wide_uncast = $unsigned(s) >> (n ^ 3'd2);
    assign wide_cast = $signed(u) >> n;
    assign wide_mixed = (s >>> (n ^ 3'd1)) + u;
    assign wide_signed = ~s;
    assign wide_shift_signed = (s >>> n) + t;
    assign wide_shift_log = (s >> n) + t;

    assign sum_signed = s + t;
    assign sum_mixed = s + v;
    assign neg = -t;
    assign inv = ~t;
    assign pick_signed = n[0] ? s : t;
    assign pick_mixed = n[0] ? s : v;
    assign product_signed = s * t;
    assign product_mixed = s * v;

    assign flags = {s < t, s < v, $signed(u) < t, $unsigned(s) < t, s > -1, u > -1,
                    s == t, s == v, t >= 4'sd0, |(s >> 5), &(s >>> 5), s[5:2] < t};
    wire signed [3:0] w = v;
    assign unsigned_flags = {$unsigned(s) < $unsigned(t), $unsigned(t) > $unsigned(w),
                             $unsigned(s) >= $unsigned(s >>> 1), $signed(u) < s, s > $signed(u),
                             $signed(v) <= t, $signed(u) > 0, $signed(v) < -1, u[3:0] < w,
                             $signed(u[3:0]) < w, $unsigned(t) == u, t == $signed(v)};
    assign literal_flags = {s > -1, s < -4'sd3, t <= 4'sb1110, t > 4'b1110, s >= 5, u >= -1,
                            s != -32, t < -2 + 1, s > 6'sd31, s > 'sd2, t >= 'd1, u < 9};

    // division and remainder follow the operands' signedness at any width
    assign quotient = s / $signed({1'b0, n});
    assign remainder = s % $signed({1'b0, n});
    assign quotient_cast = $signed(u) / $signed({1'b0, n});
    assign quotient_uncast = $unsigned(s) / $unsigned(t);
    assign quotient_literal = s / -3;

    assign literal_sum = s + -4'sd3;
    assign literal_product = t * -3;

    // '$unsigned(..)' keeps what is inside it signed, whatever is around it
    assign isolated_sum = $unsigned(s >>> n) + u;
    assign isolated_pick = n[1] ? $unsigned(s >>> 2) : u;
    assign isolated_quotient = $unsigned(s / -3) ^ u;
    assign isolated_less = $unsigned(s >>> 1) < u;
endmodule
