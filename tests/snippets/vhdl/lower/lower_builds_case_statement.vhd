entity e is
  port (clk : in std_logic;
        sel : in std_logic_vector(1 downto 0);
        y : out std_logic);
end e;
architecture rtl of e is
begin
  process (sel) is
  begin
    case sel is
      when "00" | "01" => y <= '1';
      when others => y <= '0';
    end case;
  end process;
end rtl;
