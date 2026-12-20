-- An initial value naming two signals: the message names the first by name, on every platform.
library ieee;
use ieee.std_logic_1164.all;

entity m is
    port (y : out std_logic);
end entity;

architecture rtl of m is
    type pair_t is array (0 to 1) of std_logic;
    signal zeta, alpha : std_logic;
    signal pair : pair_t := (zeta, alpha);
begin
    y <= pair(0);
end architecture;
