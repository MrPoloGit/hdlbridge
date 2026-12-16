// An unpacked array port has no Verilog-2005 form without '--opt array-port=flatten'.
module sv_pick (
    input  logic [3:0] words_i [4],
    input  logic [1:0] sel_i,
    output logic [3:0] word_o
);
  assign word_o = words_i[sel_i];
endmodule
