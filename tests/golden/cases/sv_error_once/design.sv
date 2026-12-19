// One mistake is one error, in the messages and in the report.
module bad(input logic a, output logic y);
  assign y = a + nothing;
endmodule
