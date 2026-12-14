entity leaf is
  generic (G : std_logic := '1');
  port (a : in std_logic := G; q : out std_logic);
end leaf;
architecture rtl of leaf is
begin
  q <= a;
end rtl;
entity top is
  port (q : out std_logic);
end top;
architecture rtl of top is
begin
  u0 : entity work.leaf port map (q => q);
end rtl;
