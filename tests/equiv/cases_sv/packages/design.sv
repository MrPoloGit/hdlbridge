// Package constants, types and functions; enums, packed structs, patterns and 'unique case'.
package ops_pkg;
  parameter int unsigned Width = 8;
  localparam logic [Width-1:0] Seed = 8'h5a;

  typedef enum logic [1:0] {
    OP_ADD,
    OP_SUB,
    OP_XOR = 2'b11,
    OP_AND = 2'b10
  } op_e;

  typedef struct packed {
    op_e              op;
    logic             valid;
    logic [Width-1:0] a;
    logic [Width-1:0] b;
  } request_t;

  typedef struct packed {
    logic             valid;
    logic             zero;
    logic [Width-1:0] value;
  } response_t;

  function automatic logic [Width-1:0] mix(logic [Width-1:0] x, input logic [Width-1:0] y);
    return (x ^ Seed) + y;
  endfunction
endpackage

module packages
  import ops_pkg::*;
(
    input  logic                      clk_i,
    input  logic                      rst_ni,
    input  logic [2*Width+2:0]        flat_i,
    output ops_pkg::response_t        response_o,
    output logic [Width-1:0]          mixed_o,
    output op_e                       last_op_o,
    output logic [2:0]                seen_o
);
  request_t request;
  response_t next, held;
  op_e last_q;
  logic [2:0] seen_q;

  assign request = request_t'(flat_i);
  assign mixed_o = mix(request.a, request.b);

  always_comb begin
    next = '{valid: request.valid, default: '0};
    unique case (request.op)
      OP_ADD: next.value = request.a + request.b;
      OP_SUB: next.value = request.a - request.b;
      OP_XOR: next.value = request.a ^ request.b;
      default: next.value = request.a & request.b;
    endcase
    next.zero = next.value == '0;
  end

  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      held <= '0;
      last_q <= OP_ADD;
      seen_q <= '0;
    end else if (request.valid) begin
      held <= next;
      last_q <= request.op;
      seen_q <= seen_q + 3'(1);
    end
  end

  assign response_o = held;
  assign last_op_o = last_q;
  assign seen_o = seen_q;
endmodule
