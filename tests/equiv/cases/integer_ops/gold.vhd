library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity integer_ops is
    port (
        a, b           : in  unsigned(3 downto 0);
        s              : in  signed(3 downto 0);
        v              : in  std_logic_vector(3 downto 0);
        lt, wide, part : out std_logic;
        sum, diff, rem3, sh, el, fld, fn, neg : out std_logic_vector(7 downto 0)
    );
end entity;

architecture rtl of integer_ops is
    type vec_t is array (0 to 1) of signed(3 downto 0);
    type rec_t is record
        u : unsigned(3 downto 0);
    end record;
    signal arr : vec_t;
    signal rec : rec_t;

    function bump_f(n : signed(3 downto 0)) return std_logic_vector is
        variable r : std_logic_vector(7 downto 0);
    begin
        r := std_logic_vector(to_signed(to_integer(n) + 100, 8));
        return r;
    end function;
begin
    arr(0) <= s;
    arr(1) <= signed(v);
    rec.u  <= a;

    -- a negative value against an unsigned one, and a sum wider than its operands
    lt   <= '1' when to_integer(s) < to_integer(b) else '0';
    wide <= '1' when to_integer(a) + to_integer(b) > to_integer(a) else '0';
    part <= '1' when to_integer(s(2 downto 0)) > 2 else '0';

    sum  <= std_logic_vector(to_signed(to_integer(s) + to_integer(a), 8));
    diff <= std_logic_vector(to_signed(to_integer(a) - to_integer(b) - 1, 8));
    rem3 <= std_logic_vector(to_signed(to_integer(s) mod 3, 8));
    sh   <= std_logic_vector(to_signed(to_integer(shift_right(s, 1)), 8));
    el   <= std_logic_vector(to_signed(to_integer(arr(1)), 8));
    fld  <= std_logic_vector(to_unsigned(to_integer(rec.u) * to_integer(b), 8));
    fn   <= bump_f(s);
    neg  <= std_logic_vector(to_signed(-to_integer(a), 8));
end architecture;
