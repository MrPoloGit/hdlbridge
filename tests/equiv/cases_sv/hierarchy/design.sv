// Instances with enum and type-sized parameters, a generate with its own 'genvar', and
// structs passed through ports.
package shape_pkg;
  typedef enum bit [1:0] { KindNone, KindInvert, KindRotate } kind_e;
  typedef struct packed {
    logic [3:0] high;
    logic [3:0] low;
  } halves_t;
endpackage

module stage
  import shape_pkg::*;
#(
    parameter kind_e Kind = KindNone,
    parameter int unsigned W = 8
) (
    input  logic         clk_i,
    input  logic [W-1:0] data_i,
    output logic [W-1:0] data_o
);
  logic [W-1:0] next;

  if (Kind == KindInvert) begin : gen_invert
    assign next = ~data_i;
  end else if (Kind == KindRotate) begin : gen_rotate
    assign next = {data_i[W-2:0], data_i[W-1]};
  end else begin : gen_pass
    assign next = data_i;
  end

  always_ff @(posedge clk_i) data_o <= next;
endmodule

module hierarchy (
    input  logic                 clk_i,
    input  shape_pkg::halves_t   in_i,
    output shape_pkg::halves_t   out_o,
    output logic [7:0]           chain_o
);
  logic [7:0] link[3];

  stage #(.Kind(shape_pkg::KindInvert), .W(4)) u_high (
      .clk_i,
      .data_i(in_i.high),
      .data_o(out_o.high)
  );

  stage #(.Kind(shape_pkg::KindRotate), .W(4)) u_low (
      .clk_i(clk_i),
      .data_i(in_i.low),
      .data_o(out_o.low)
  );

  assign link[0] = in_i;

  for (genvar i = 0; i < 2; i++) begin : gen_chain
    stage #(.Kind(shape_pkg::kind_e'(i + 1))) u_stage (
        .clk_i(clk_i),
        .data_i(link[i]),
        .data_o(link[i+1])
    );
  end

  assign chain_o = link[2];
endmodule
