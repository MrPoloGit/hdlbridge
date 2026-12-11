entity e is end e;
architecture rtl of e is
begin
  process is
  begin
    assert a = '1' report "say ""hi""";
  end process;
end rtl;
