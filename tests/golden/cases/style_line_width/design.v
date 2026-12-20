module m (input wire [15:0] first_operand, input wire [15:0] second_operand,
          input wire choose, output wire [15:0] result, output wire space);
    // a comment that is much longer than forty columns is left as it is
    assign result = choose ? first_operand + second_operand : first_operand ^ second_operand;
    assign space = first_operand[7:0] == " " && second_operand[7:0] == "\"";
endmodule
