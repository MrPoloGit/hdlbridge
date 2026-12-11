entity e is
  port (clk, rst : in std_logic;
        q : out std_logic_vector(3 downto 0));
end e;
architecture rtl of e is
  signal q_i : std_logic_vector(3 downto 0);
begin
  process (clk) is
  begin
    if rst = '1' then
      q_i <= (others => '0');
    elsif rising_edge(clk) then
      q_i <= q_i + 1;
    end if;
  end process;
  q <= q_i;
end rtl;
