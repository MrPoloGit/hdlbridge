// An unpacked array port as one vector, the first element in the top bits.
module sv_pick (
    input  logic [3:0] words_i [4],
    input  logic [1:0] sel_i,
    output logic [3:0] word_o
);
  assign word_o = words_i[sel_i];
endmodule
