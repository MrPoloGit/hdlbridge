library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity local_constants is
    generic (
        DEPTH : natural := 16
    );
    port (
        d    : in  std_logic_vector(15 downto 0);
        hit  : out std_logic;
        fix  : out std_logic_vector(2 downto 0);
        word : out std_logic_vector(3 downto 0);
        par  : out std_logic
    );
end entity local_constants;

architecture rtl of local_constants is
    function clog_f(n : natural) return natural is
    begin
        for i in 0 to 31 loop
            if (2**i) >= n then
                return i;
            end if;
        end loop;
        return 32;
    end function clog_f;

    function parity_f(a, b, c : std_logic) return std_logic is
        variable acc : std_logic := '1';
    begin
        acc := acc xor a xor b xor c;
        return acc;
    end function parity_f;

    constant aw_c   : natural := clog_f(DEPTH);
    constant size_c : natural := 2**aw_c;
    constant wide_c : boolean := boolean(DEPTH > 4) and true;
    constant tag_c  : std_logic_vector(2 downto 0) := "101";
    signal idx : std_logic_vector(aw_c-1 downto 0);
begin
    idx  <= d(aw_c+1 downto 2);
    hit  <= '1' when to_integer(unsigned(idx)) = size_c - 1 else '0';
    fix  <= tag_c when wide_c else "000";
    word <= idx;
    par  <= parity_f(d(0), d(1), d(2));
end architecture rtl;
