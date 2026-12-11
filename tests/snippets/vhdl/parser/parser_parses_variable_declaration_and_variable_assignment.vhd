entity e is end e;
architecture rtl of e is
begin
  process is
    variable count, total : std_logic_vector(3 downto 0);
  begin
    count := count + 1;
  end process;
end rtl;
