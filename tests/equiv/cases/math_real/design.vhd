use work.math_real_pkg.all;

entity math_real is
    port (
        clk  : in  std_logic;
        addr : in  std_logic_vector(ADDR_WIDTH - 1 downto 0);
        q    : out std_logic_vector(ADDR_WIDTH - 1 downto 0)
    );
end entity math_real;

architecture rtl of math_real is
begin
    process (clk) is
    begin
        if rising_edge(clk) then
            q <= addr;
        end if;
    end process;
end architecture rtl;
