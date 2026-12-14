// Tasks: module registers written directly, arguments of each direction, nesting, loops.
module tasks_inline (
    input clk,
    input [7:0] a, b,
    output reg [7:0] high, low, swapped_a, swapped_b,
    output reg [7:0] counted,
    output reg [7:0] registered,
    output reg [3:0] parity,
    output reg [7:0] bumped
);
    reg [7:0] scratch;
    integer i;

    // Writes module registers, and reads back what it wrote.
    task order;
        begin
            high = a;
            low = b;
            if (low > high) begin
                scratch = low;
                low = high;
                high = scratch;
            end
        end
    endtask

    task swap;
        inout [7:0] x, y;
        reg [7:0] held;
        begin
            held = x;
            x = y;
            y = held;
        end
    endtask

    task add_one(input [7:0] value, output [7:0] result);
        begin
            value = value + 1; // an input is the task's own copy
            result = value;
        end
    endtask

    task add_two(input [7:0] value, output [7:0] result);
        reg [7:0] once;
        begin
            add_one(value, once);
            add_one(once, result);
        end
    endtask

    task accumulate;
        input [7:0] value;
        begin
            counted = counted + {7'b0, value[i]};
        end
    endtask

    task load;
        input [7:0] value;
        registered <= value;
    endtask

    always @* begin
        order;
        swapped_a = a;
        swapped_b = b;
        swap(swapped_a, swapped_b);
        add_two(a, bumped);
        add_two(b, scratch);
        bumped = bumped ^ scratch;
    end

    always @* begin
        counted = 0;
        for (i = 0; i < 8; i = i + 1)
            accumulate(a);
        parity = counted[3:0];
    end

    always @(posedge clk)
        load(a ^ b);
endmodule
