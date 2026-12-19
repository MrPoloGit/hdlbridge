library ieee;
use ieee.std_logic_1164.all;

package types is
  type pair is record
    logic : std_logic;
    other : std_logic;
  end record;
end package;
