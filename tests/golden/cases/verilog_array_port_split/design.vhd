library ieee;
use ieee.std_logic_1164.all;

package bus_pkg is
    type word_array is array (0 to 3) of std_logic_vector(7 downto 0);
end package;

library ieee;
use ieee.std_logic_1164.all;
use work.bus_pkg.all;

entity array_port is
    port (words : in word_array; q : out std_logic_vector(7 downto 0));
end entity;

architecture rtl of array_port is
begin
    q <= words(0);
end architecture;
