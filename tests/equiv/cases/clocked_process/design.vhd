library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity clocked_process is
    port (
        clk, rst, en : in  std_logic;
        a, b         : in  std_logic_vector(7 downto 0);
        addr         : in  std_logic_vector(1 downto 0);
        sum, count   : out std_logic_vector(7 downto 0);
        nibbles      : out std_logic_vector(7 downto 0);
        mirrored     : out std_logic_vector(3 downto 0);
        dout         : out std_logic_vector(7 downto 0)
    );
end entity;

architecture rtl of clocked_process is
    type mem_t is array (0 to 3) of std_logic_vector(7 downto 0);
    signal mem    : mem_t;
begin
    -- a temporary, and a variable that counts between clocks
    process (clk, rst)
        variable t : unsigned(7 downto 0);
        variable n : unsigned(7 downto 0);
    begin
        if rst = '1' then
            sum   <= (others => '0');
            count <= (others => '0');
            n     := (others => '0');
        elsif rising_edge(clk) then
            t := unsigned(a) + unsigned(b);
            if en = '1' then
                n   := n + 1;
                sum <= std_logic_vector(t);
            end if;
            count <= std_logic_vector(n);
        end if;
    end process;

    -- two processes, each driving its own half of one signal
    process (clk)
    begin
        if rising_edge(clk) then
            if en = '1' then
                nibbles(3 downto 0) <= a(3 downto 0);
            end if;
        end if;
    end process;

    process (clk)
    begin
        if rising_edge(clk) then
            nibbles(7 downto 4) <= nibbles(3 downto 0);
            nibbles(4)          <= b(0);
        end if;
    end process;

    bits : for i in 0 to 3 generate
        process (clk)
        begin
            if rising_edge(clk) then
                if rst = '1' then
                    mirrored(i) <= '0';
                elsif en = '1' then
                    mirrored(i) <= a(3 - i);
                end if;
            end if;
        end process;
    end generate;

    -- writes a memory, so it has to stay one block
    process (clk)
    begin
        if rising_edge(clk) then
            if en = '1' then
                mem(to_integer(unsigned(addr))) <= a;
            end if;
            dout <= mem(to_integer(unsigned(addr)));
        end if;
    end process;
end architecture;
