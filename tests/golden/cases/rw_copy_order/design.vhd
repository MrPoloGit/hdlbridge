-- Several copies for reading back: they come out sorted by name, the same on every platform.
library ieee;
use ieee.std_logic_1164.all;

entity m is
    port (
        d : in  std_logic;
        y : out std_logic
    );
end entity;

architecture rtl of m is
    signal zeta, beta, omega, alpha, gamma, delta : std_logic;
begin
    process (all) begin
        zeta <= d;
        beta <= zeta;
        omega <= beta;
        alpha <= omega;
        gamma <= alpha;
        delta <= gamma;
        y <= delta;
    end process;
end architecture;
