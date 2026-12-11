library ieee;
use ieee.std_logic_1164.all;

entity subprogram is
    port (
        a : in  std_logic_vector(3 downto 0);
        b : in  std_logic_vector(3 downto 0);
        q : out std_logic_vector(3 downto 0)
    );
end entity subprogram;

architecture rtl of subprogram is
    function my_max(x, y : std_logic_vector(3 downto 0)) return std_logic_vector is
        variable r : std_logic_vector(3 downto 0);
    begin
        if x > y then
            r := x;
        else
            r := y;
        end if;
        return r;
    end function my_max;
begin
    q <= my_max(a, b);
end architecture rtl;
