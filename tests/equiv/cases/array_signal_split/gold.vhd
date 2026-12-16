library ieee;
use ieee.std_logic_1164.all;

package sig_pkg is
    type word_array is array (0 to 3) of std_logic_vector(7 downto 0);
end package sig_pkg;

library ieee;
use ieee.std_logic_1164.all;
use work.sig_pkg.all;

entity rotate_lanes is
    port (
        a : in  word_array;
        b : out word_array
    );
end entity rotate_lanes;

architecture rtl of rotate_lanes is
begin
    b(0) <= a(1);
    b(1) <= a(2);
    b(2) <= a(3);
    b(3) <= a(0) xor a(1);
end architecture rtl;

library ieee;
use ieee.std_logic_1164.all;
use work.sig_pkg.all;

entity array_signal_split is
    port (
        x : in  std_logic_vector(7 downto 0);
        y : in  std_logic_vector(7 downto 0);
        q : out std_logic_vector(7 downto 0);
        r : out std_logic_vector(7 downto 0)
    );
end entity array_signal_split;

architecture rtl of array_signal_split is
    signal mid  : word_array;
    signal back : word_array;
begin
    mid(0) <= x;
    mid(1) <= y;
    mid(2) <= x xor y;
    mid(3) <= not x;
    lanes : entity work.rotate_lanes port map (a => mid, b => back);
    q <= back(3);
    r <= back(0);
end architecture rtl;
