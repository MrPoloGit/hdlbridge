-- A vector combined with an integer keeps the vector's width, so it wraps there: with constants,
-- signals, function results, generate variables and unsized vectors. A product is twice as wide.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity integer_operand_widths is
    generic (W : integer := 4; N : integer := 2);
    port (
        a, b : in  unsigned(3 downto 0);
        s    : in  signed(3 downto 0);
        p    : in  unsigned(W - 1 downto 0);
        w32  : in  unsigned(31 downto 0);
        y    : out std_logic_vector(11 downto 0);
        h    : out std_logic_vector(N - 1 downto 0);
        g    : out std_logic_vector(N - 1 downto 0);
        z    : out unsigned(7 downto 0);
        pz   : out unsigned(2 * W - 1 downto 0)
    );
end entity;

architecture rtl of integer_operand_widths is
    constant K    : integer := 5;
    constant base : unsigned(7 downto 0) := x"E0";
    signal m : integer range 0 to 15;

    function inc(x : unsigned(3 downto 0)) return unsigned is
        variable r : unsigned(3 downto 0);
    begin
        r := x + 1;
        return r;
    end function;
begin
    m <= to_integer(b);

    per_lane : for i in 0 to N - 1 generate
        h(i) <= '1' when a = (base(7 downto 4) + i) else '0';
        g(i) <= '1' when w32 + i = 4 else '0';
    end generate;

    y(0) <= '1' when a + K < 4 else '0';
    y(1) <= '1' when a + m < 4 else '0';
    y(2) <= '1' when a - m > 12 else '0';
    y(3) <= '1' when inc(a) + K < 4 else '0';
    y(4) <= '1' when s + K < 2 else '0';
    y(5) <= '1' when p + K < 4 else '0';
    y(6) <= '1' when p * p > 20 else '0';
    y(7) <= '1' when p * K > 20 else '0';
    y(8) <= '1' when a * 3 > 17 else '0';
    y(9) <= '1' when w32 + 7 = 4 else '0';
    y(10) <= '1' when w32 + K = 4 else '0';
    y(11) <= '1' when base + m < 4 else '0';
    z <= resize(a * K, 8);
    pz <= p * p;
end architecture;
