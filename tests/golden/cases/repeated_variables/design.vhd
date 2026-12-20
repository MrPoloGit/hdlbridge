-- Two processes with a variable of one name: each declares its own, so neither hides the other.
library ieee;
use ieee.std_logic_1164.all;

entity m is
    port (
        a, b : in  std_logic;
        x, y : out std_logic
    );
end entity;

architecture rtl of m is
begin
    first : process (a, b)
        variable t : std_logic;
    begin
        t := a and b;
        x <= t;
    end process;

    second : process (a, b)
        variable t : std_logic;
    begin
        t := a or b;
        y <= t;
    end process;
end architecture;
