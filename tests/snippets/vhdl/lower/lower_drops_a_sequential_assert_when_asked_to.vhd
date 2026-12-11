entity e is
  port (a : in std_logic);
end e;
architecture rtl of e is
begin
  process(a) begin
    assert a = '1';
  end process;
end rtl;
