module fsm(input wire clk, input wire rst, input wire go, input wire [1:0] sel,
           output reg busy, output wire done, output reg [3:0] y);
    localparam IDLE = 2'd0, RUN = 2'd1, DONE = 2'd2;
    localparam A = 0, B = 1;
    reg [1:0] state = IDLE, next;
    reg other;
    always @(posedge clk)
        if (rst) state <= IDLE;
        else state <= next;
    always @* begin
        next = state;
        case (state)
            IDLE: if (go) next = RUN;
            RUN: next = go ? RUN : DONE;
            default: next = IDLE;
        endcase
    end
    always @(posedge clk) other <= (other == A) ? B : A;
    always @* begin
        busy = state != IDLE;
        case (sel)
            2'd0: y = 4'd1;
            2'd1: y = 4'd2;
            2'd2: y = 4'd4;
            2'd3: y = 4'd8;
        endcase
    end
    assign done = state == DONE && other == B;
endmodule
