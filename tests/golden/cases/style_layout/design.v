module m(input wire a, output wire y);
    leaf u (.a(a), .y(y));
endmodule

module other(input wire a, output wire y);
    assign y = !a;
endmodule
