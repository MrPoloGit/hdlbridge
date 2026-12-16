library ieee;
use ieee.std_logic_1164.all;

package split_pkg is
    type bus_t is record
        data : std_logic_vector(7 downto 0);
        oe   : std_logic;
    end record;
    type word_array is array (0 to 1) of std_logic_vector(3 downto 0);
end package split_pkg;

library ieee;
use ieee.std_logic_1164.all;
use work.split_pkg.all;

entity inout_split is
    port (
        en : in    std_logic;
        d  : in    std_logic_vector(7 downto 0);
        b  : inout bus_t;
        w  : inout word_array;
        q  : out   std_logic_vector(7 downto 0);
        r  : out   std_logic_vector(3 downto 0)
    );
end entity inout_split;

architecture rtl of inout_split is
begin
    b.data <= d when en = '1' else (others => 'Z');
    b.oe   <= en;
    w(0)   <= d(3 downto 0) when en = '1' else (others => 'Z');
    w(1)   <= d(7 downto 4) when en = '0' else (others => 'Z');
    q      <= b.data when en = '1' else (others => '0');
    r      <= w(0) xor w(1);
end architecture rtl;
