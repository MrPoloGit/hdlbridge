library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

package lane_pkg is
    type word_array is array (0 to 3) of std_logic_vector(7 downto 0);
end package lane_pkg;

library ieee;
use ieee.std_logic_1164.all;
use work.lane_pkg.all;

entity swap_lanes is
    port (
        a : in  word_array;
        b : out word_array
    );
end entity swap_lanes;

architecture rtl of swap_lanes is
begin
    b(0) <= a(3);
    b(1) <= a(2);
    b(2) <= a(1) xor a(0);
    b(3) <= a(0);
end architecture rtl;

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use work.lane_pkg.all;

entity array_ports is
    port (
        words : in  word_array;
        sel   : in  std_logic_vector(1 downto 0);
        picked : out std_logic_vector(7 downto 0);
        swapped : out word_array
    );
end entity array_ports;

architecture rtl of array_ports is
begin
    picked <= words(to_integer(unsigned(sel)));
    lanes : entity work.swap_lanes port map (a => words, b => swapped);
end architecture rtl;
