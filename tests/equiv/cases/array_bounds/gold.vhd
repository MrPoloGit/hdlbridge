library ieee;
use ieee.std_logic_1164.all;

entity array_bounds is
    generic (N : natural := 1; M : natural := 3);
    port (
        a       : in  std_logic_vector(3 downto 0);
        b       : in  std_logic_vector(3 downto 0);
        single  : out std_logic_vector(3 downto 0);
        lowest  : out std_logic_vector(3 downto 0);
        highest : out std_logic_vector(3 downto 0);
        first   : out std_logic_vector(3 downto 0)
    );
end entity array_bounds;

architecture rtl of array_bounds is
    type one_t is array (N-1 downto 0) of std_logic_vector(3 downto 0);
    type many_t is array (M-1 downto 0) of std_logic_vector(3 downto 0);
    signal one : one_t;
    signal many : many_t;
begin
    one <= (others => a);
    single <= one(one'low) and one(one'high);

    many(many'low) <= a;
    many(1) <= a and b;
    many(many'high) <= b;
    lowest <= many(many'low);
    highest <= many(many'high);
    first <= many(many'left);
end architecture rtl;
