library ieee;
use ieee.std_logic_1164.all;

entity child is
  generic (N : natural; INVERT : boolean);
  port (d : in std_logic_vector(N-1 downto 0); y : out std_logic_vector(N-1 downto 0));
end child;

architecture rtl of child is
  signal t : std_logic_vector(N-1 downto 0);
begin
  gen_inv : if INVERT generate
    t <= not d;
  end generate;
  gen_pass : if not INVERT generate
    t <= d;
  end generate;
  gen_bits : for i in 0 to N-1 generate
    y(i) <= t(i);
  end generate;
end rtl;

library ieee;
use ieee.std_logic_1164.all;

entity structural_generic is
  generic (W : natural := 4; FLIP : boolean := true);
  port (a : in std_logic_vector(W-1 downto 0); z : out std_logic_vector(W-1 downto 0));
end structural_generic;

architecture rtl of structural_generic is
begin
  u : entity work.child generic map (N => W, INVERT => FLIP) port map (d => a, y => z);
end rtl;
