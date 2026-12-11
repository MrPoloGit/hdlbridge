entity e is end e;
architecture rtl of e is
  component sub is
    generic (WIDTH : integer := 8);
    port (clk : in std_logic; d : in std_logic_vector(7 downto 0));
  end component sub;
begin
  u1 : component sub
    generic map (WIDTH => 16)
    port map (clk => clk, d => open);
end rtl;
