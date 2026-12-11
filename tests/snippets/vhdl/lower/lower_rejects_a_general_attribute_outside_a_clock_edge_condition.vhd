entity e is
  port (clk : in std_logic;
        s : in std_logic_vector(3 downto 0);
        y : out std_logic);
end e;
architecture rtl of e is
begin
  process (clk)
  begin
    if s'length = 4 then
      y <= '1';
    end if;
  end process;
end rtl;
