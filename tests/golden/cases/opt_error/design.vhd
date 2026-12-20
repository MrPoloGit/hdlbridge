library ieee;
use ieee.std_logic_1164.all;
use work.defs.all;

entity design is
  generic (G : std_logic_vector(1 downto 0) := "-0");
  port (
    clk, d : in std_logic;
    q, r, s : out std_logic;
    t : out std_logic := '0';
    v : out std_logic_vector(1 downto 0);
    w : out std_logic_vector(3 downto 0));
end entity;

architecture rtl of design is
  type pair is record
    a, b : std_logic;
  end record;
  signal p : pair;
  signal zero : std_logic := '0';
  shared variable store : std_logic;
begin
  p.a <= d;
  v <= Weak;
  w <= "10" & G;

  process (all) is
  begin
    q <= d;
    r <= q;
    if d = 'H' then
      s <= 'Z';
    else
      s <= 'X';
    end if;
  end process;

  process (clk) is
    variable toggle : std_logic;
    variable bits : std_logic_vector(1 downto 0);
    variable fresh : std_logic;
  begin
    if rising_edge(clk) then
      fresh := d;
      toggle := not toggle;
      bits(0) := fresh;
      t <= toggle xor bits(1);
      store := d;
    end if;
  end process;

  process is
  begin
    wait until rising_edge(clk);
    zero <= d;
  end process;
end architecture;
