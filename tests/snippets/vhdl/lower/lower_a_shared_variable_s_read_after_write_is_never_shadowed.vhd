entity e is
  port (a : in std_logic_vector(3 downto 0); y : out std_logic_vector(3 downto 0));
end e;
architecture rtl of e is
  shared variable tmp : std_logic_vector(3 downto 0);
begin
  process (a) is
  begin
    tmp := a;
    y <= tmp;
  end process;
end rtl;
