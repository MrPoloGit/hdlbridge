module foo(input wire a, output wire y);
    assign y = a;
endmodule

module Foo(input wire a, output wire y);
    assign y = ~a;
endmodule
