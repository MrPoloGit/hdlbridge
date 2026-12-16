// 'always_latch', functions that return early, 'case inside', 'casez', '1 and signed casts.
module procedures (
    input  logic        clk_i,
    input  logic        enable_i,
    input  logic [7:0]  a_i,
    input  logic [7:0]  b_i,
    output logic [7:0]  latched_o,
    output logic [7:0]  clamped_o,
    output logic [2:0]  first_o,
    output logic [1:0]  range_o,
    output logic [8:0]  difference_o,
    output logic [7:0]  ones_o,
    output logic        less_o
);
  typedef logic [7:0] byte_t;

  function automatic byte_t clamp(byte_t value, byte_t top);
    if (value > top) begin
      return top;
    end
    return value;
  endfunction

  always_latch begin
    if (enable_i) latched_o <= a_i;
  end

  assign clamped_o = clamp(a_i, b_i);

  always_comb begin
    priority casez (a_i)
      8'b1???_????: first_o = 3'd7;
      8'b01??_????: first_o = 3'd6;
      8'b001?_????: first_o = 3'd5;
      default: first_o = 3'd0;
    endcase
  end

  always_comb begin
    case (b_i) inside
      [8'd0 : 8'd9]: range_o = 2'd0;
      8'd10, [8'd200 : 8'd255]: range_o = 2'd1;
      8'b0101_????: range_o = 2'd2;
      default: range_o = '1;
    endcase
  end

  logic signed [7:0] sa, sb;
  assign sa = signed'(a_i);
  assign sb = signed'(b_i);
  assign difference_o = 9'(sa - sb);
  assign less_o = sa < sb;
  assign ones_o = enable_i ? '1 : unsigned'(sa);
endmodule
