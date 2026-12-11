entity e is end e;
architecture rtl of e is
begin
  process (sel) is
  begin
    case sel is
      when "00" | "01" => y <= '1';
      when "10" => y <= '0';
      when others => y <= 'X';
    end case;
  end process;
end rtl;
