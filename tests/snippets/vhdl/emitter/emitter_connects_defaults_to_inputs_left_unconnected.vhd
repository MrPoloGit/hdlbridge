entity leaf is
  port (a : in std_logic := 'H';
        b : in std_logic_vector(3 downto 0) := (others => 'L');
        c : in std_logic_vector(3 downto 0) := "1010";
        q : out std_logic);
end leaf;
architecture rtl of leaf is
begin
  q <= a;
end rtl;
entity top is
  port (y : out std_logic);
end top;
architecture rtl of top is
begin
  u0 : entity work.leaf port map (a => open);
end rtl;
