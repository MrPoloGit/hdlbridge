entity e is
  port (count : in std_logic_vector(7 downto 0);
        clk : in std_logic;
        at_max : out std_logic);
end e;
architecture rtl of e is
begin
  process (count)
  begin
    if count = std_logic_vector(MAX_COUNT) then
      at_max <= '1';
    else
      at_max <= '0';
    end if;
  end process;
end rtl;
