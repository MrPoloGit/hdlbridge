// State constants that can become enumerations, signals that only look as if they could, and
// 'case' statements that are and aren't unique.
module driver(input wire a, output wire [1:0] o);
    assign o = {a, ~a};
endmodule

module state_machines(
    input wire clk, input wire rst, input wire go, input wire [1:0] sel, input wire [2:0] word,
    output reg [3:0] out_a, out_b, out_c, out_d,
    output reg [1:0] count,
    output wire [5:0] flags
);
    // sized constants: reset by number, chosen by '?:', compared both ways round
    localparam [1:0] IDLE = 2'd0, RUN = 2'd2, DONE = 2'd3;
    reg [1:0] state, next;
    always @(posedge clk)
        if (rst) state <= 2'd0;
        else state <= next;
    always @* begin
        next = state;
        case (state)
            IDLE: if (go) next = RUN;
            RUN: next = go ? (sel[0] ? RUN : DONE) : IDLE;
            default: next = IDLE;
        endcase
    end

    // 'integer' constants, every value covered without a 'default'
    localparam S0 = 0, S1 = 1, S2 = 2, S3 = 3;
    reg [1:0] step = S1;
    always @(posedge clk)
        case (step)
            S0: step <= S1;
            S1: step <= go ? S2 : S0;
            S2: step <= S3;
            S3: step <= S0;
        endcase

    // two constants over one bit
    localparam NO = 1'b0, YES = 1'b1;
    reg seen;
    always @(posedge clk) seen <= (rst || seen == NO) ? (go ? YES : NO) : NO;

    // stays 'logic': counted
    localparam [1:0] FIRST = 2'd0, LAST = 2'd3;
    reg [1:0] tally;
    always @(posedge clk)
        if (rst || tally == LAST) tally <= FIRST;
        else tally <= tally + 2'd1;

    // stays 'logic': a bit of it is used, or a value without a name is given
    localparam [1:0] LOW = 2'd1, HIGH = 2'd2;
    reg [1:0] bits_used, unnamed;
    always @(posedge clk) begin
        bits_used <= go ? LOW : HIGH;
        unnamed <= go ? LOW : (rst ? HIGH : 2'd3);
    end

    // stays 'logic': a submodule drives it
    localparam [1:0] UP = 2'b10, DOWN = 2'b01;
    wire [1:0] driven;
    driver u(.a(go), .o(driven));

    // labels that repeat: the first wins, so not unique
    always @* begin
        case (word)
            3'd0, 3'd1: out_a = 4'd1;
            3'd1: out_a = 4'd2;
            3'd2: out_a = 4'd3;
            default: out_a = 4'd0;
        endcase
        out_b = 4'd0;
        case (word)
            3'd0: out_b = 4'd9;
            3'd5: out_b = 4'd6;
        endcase
        case (sel)
            2'd0: out_c = 4'd1;
            2'd1: out_c = 4'd2;
            2'd2: out_c = 4'd4;
            2'd3: out_c = 4'd8;
        endcase
        case (word)
            3'd7: out_d = {2'b00, state};
            3'd6: out_d = {2'b00, step};
            default: out_d = {3'b000, seen};
        endcase
        count = tally;
    end

    assign flags = {state == DONE, step == S3, bits_used[1], unnamed == HIGH, driven == UP,
                    driven == DOWN};
endmodule
