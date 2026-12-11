package comp_pkg is
  component sub is
    generic (WIDTH : integer := 8);
    port (clk : in std_logic;
          d : in std_logic_vector(WIDTH - 1 downto 0);
          q : out std_logic_vector(WIDTH - 1 downto 0));
  end component sub;
end package comp_pkg;

entity sub is
  generic (WIDTH : integer := 8);
  port (clk : in std_logic;
        d : in std_logic_vector(WIDTH - 1 downto 0);
        q : out std_logic_vector(WIDTH - 1 downto 0));
end sub;

architecture rtl of sub is
begin
  q <= d;
end rtl;

entity top is
  port (clk : in std_logic; din, dout : inout std_logic_vector(7 downto 0));
end top;

use work.comp_pkg.all;
architecture rtl of top is
begin
  u1 : component sub port map (clk => clk, d => din, q => dout);
end rtl;
